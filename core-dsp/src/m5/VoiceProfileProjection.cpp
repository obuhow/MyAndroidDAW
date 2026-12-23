#include "dsp/m5/VoiceProfileProjection.h"
#include "dsp/m5/M5ControlProvider.h"
#include "dsp/m5/ModulationTimeline.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <new>

namespace dsp::m5 {

void VoiceProfileObservationSnapshot::publish(const VoiceProfileObservation &observation) noexcept {
    const auto &result = observation.registerResult;
    const std::uint64_t flags = static_cast<std::uint64_t>(result.label) |
                                (static_cast<std::uint64_t>(observation.effectiveProfile) << 8U) |
                                (static_cast<std::uint64_t>(result.neutral) << 16U) |
                                (static_cast<std::uint64_t>(result.valid) << 17U) |
                                (static_cast<std::uint64_t>(observation.profileApplied) << 18U) |
                                (static_cast<std::uint64_t>(observation.usingBaseBands) << 19U);
    const std::array<std::uint64_t, 7> words{
        std::bit_cast<std::uint64_t>(observation.sampleIndex),
        observation.revision,
        std::bit_cast<std::uint64_t>(result.balance),
        std::bit_cast<std::uint64_t>(result.activity),
        std::bit_cast<std::uint64_t>(result.confidence),
        std::bit_cast<std::uint64_t>(observation.pitchConfidence),
        flags};
    // Sequential consistency gives one order for sequence and payload accesses.
    // A matching even sequence therefore covers exactly one complete publication.
    const auto sequence = sequence_.load();
    sequence_.store(sequence + 1U);
    for (std::size_t i = 0; i < words.size(); ++i)
        words_[i].store(words[i]);
    sequence_.store(sequence + 2U);
}

bool VoiceProfileObservationSnapshot::tryRead(VoiceProfileObservation &observation) const noexcept {
    for (int attempt = 0; attempt < 3; ++attempt) {
        const auto before = sequence_.load();
        if (before == 0 || (before & 1U) != 0)
            continue;
        std::array<std::uint64_t, 7> words{};
        for (std::size_t i = 0; i < words.size(); ++i)
            words[i] = words_[i].load();
        if (before != sequence_.load())
            continue;
        VoiceProfileObservation result{};
        result.sampleIndex = std::bit_cast<std::int64_t>(words[0]);
        result.revision = words[1];
        result.registerResult.balance = std::bit_cast<double>(words[2]);
        result.registerResult.activity = std::bit_cast<double>(words[3]);
        result.registerResult.confidence = std::bit_cast<double>(words[4]);
        result.pitchConfidence = std::bit_cast<double>(words[5]);
        const auto flags = words[6];
        result.registerResult.label = static_cast<RegisterEstimator::Result::Label>(flags & 0xffU);
        result.effectiveProfile = static_cast<VoiceProfileIdentity>((flags >> 8U) & 0xffU);
        result.registerResult.neutral = (flags & (1U << 16U)) != 0;
        result.registerResult.valid = (flags & (1U << 17U)) != 0;
        result.profileApplied = (flags & (1U << 18U)) != 0;
        result.usingBaseBands = (flags & (1U << 19U)) != 0;
        observation = result;
        return true;
    }
    return false;
}

VoiceProfileProjection::VoiceProfileProjection() noexcept = default;

void VoiceProfileProjection::setBands(
    DynamicBiquadEQ &eq, const VoiceProfile *profile, std::size_t count,
    const std::array<DynamicBandConfig, DynamicBiquadEQ::kMaxBands> &bands,
    double sampleRate) noexcept {
    eq.prepare(sampleRate, 1);
    if (profile != nullptr && profile->dynamicBandCount != 0) {
        const auto profileCount = std::min(profile->dynamicBandCount, DynamicBiquadEQ::kMaxBands);
        eq.setBands(profile->dynamicBands.data(), profileCount);
    } else {
        eq.setBands(bands.data(), std::min(count, DynamicBiquadEQ::kMaxBands));
    }
}

bool VoiceProfileProjection::DecisionPolicy::prepare(
    const VoiceProfileProjectionConfig &config) noexcept {
    if (!(config.sampleRate == 44100.0 || config.sampleRate == 48000.0))
        return false;
    if (config.baseBandCount > DynamicBiquadEQ::kMaxBands)
        return false;
    if (config.mode != RegisterEstimator::Mode::Auto &&
        config.mode != RegisterEstimator::Mode::ManualChest &&
        config.mode != RegisterEstimator::Mode::ManualFalsetto &&
        config.mode != RegisterEstimator::Mode::ManualUnspecified)
        return false;

    if (config.sectionCount > config.sections.size())
        return false;
    for (std::size_t i = 0; i < config.sectionCount; ++i) {
        const auto &section = config.sections[i];
        if (section.startSample < 0 || section.endSample <= section.startSample ||
            (i != 0 && config.sections[i - 1].endSample > section.startSample) ||
            (section.profile != VoiceProfileIdentity::Chest &&
             section.profile != VoiceProfileIdentity::Falsetto))
            return false;
    }

    enabled = config.enabled;
    previousMode = mode = config.mode;
    sectionCount = config.sectionCount;
    sections = config.sections;
    revision = config.revision;
    hasChest = config.hasChest && config.chest.present && VoiceProfile::validate(config.chest);
    hasFalsetto =
        config.hasFalsetto && config.falsetto.present && VoiceProfile::validate(config.falsetto);
    chestUsesBase =
        !hasChest || (config.chest.dynamicBandCount == 0 && config.chest.sidechainBandCount == 0);
    falsettoUsesBase = !hasFalsetto || (config.falsetto.dynamicBandCount == 0 &&
                                        config.falsetto.sidechainBandCount == 0);
    estimator = RegisterEstimator(RegisterEstimator::Config{config.sampleRate});
    if (hasChest)
        estimator.setChestProfile(config.chest);
    if (hasFalsetto)
        estimator.setFalsettoProfile(config.falsetto);
    return true;
}

bool VoiceProfileProjection::prepare(const VoiceProfileProjectionConfig &config) noexcept {
    if (!policy_.prepare(config))
        return false;
    setBands(baseEq_, nullptr, config.baseBandCount, config.baseBands, config.sampleRate);
    setBands(chestEq_, policy_.hasChest ? &config.chest : nullptr, config.baseBandCount,
             config.baseBands, config.sampleRate);
    setBands(falsettoEq_, policy_.hasFalsetto ? &config.falsetto : nullptr, config.baseBandCount,
             config.baseBands, config.sampleRate);
    reset();
    return true;
}

void VoiceProfileProjection::reset() noexcept {
    policy_.estimator.reset();
    policy_.previousMode = policy_.mode;
    baseEq_.reset();
    chestEq_.reset();
    falsettoEq_.reset();
    lastObservation_ = {};
    lastObservation_.revision = policy_.revision;
    previousSample_ = -1;
}

std::size_t VoiceProfileProjection::allocatedBufferBytes() const noexcept {
    return baseEq_.allocatedBufferBytes() + chestEq_.allocatedBufferBytes() +
           falsettoEq_.allocatedBufferBytes();
}

VoiceProfileObservation VoiceProfileProjection::DecisionPolicy::observe(
    const ModulationFrame &frame, std::int64_t sampleIndex, std::int64_t *spanEnd) noexcept {
    using Mode = RegisterEstimator::Mode;
    using Label = RegisterEstimator::Result::Label;
    VoiceProfileObservation observation{};
    observation.sampleIndex = sampleIndex;
    observation.revision = revision;
    if (!enabled)
        return observation;

    auto effectiveMode = mode;
    const auto last = sections.begin() + sectionCount;
    const auto next = std::upper_bound(sections.begin(), last, sampleIndex,
                                       [](auto sample, const VoiceProfileSection &section) {
                                           return sample < section.startSample;
                                       });
    if (next != sections.begin() && sampleIndex < (next - 1)->endSample) {
        const auto &section = *(next - 1);
        effectiveMode = section.profile == VoiceProfileIdentity::Chest ? Mode::ManualChest
                                                                       : Mode::ManualFalsetto;
        if (spanEnd)
            *spanEnd = std::min(*spanEnd, section.endSample);
    } else if (spanEnd && next != last) {
        *spanEnd = std::min(*spanEnd, next->startSample);
    }

    if (effectiveMode != previousMode)
        estimator.reset();
    previousMode = effectiveMode;
    const bool validPitch = (frame.validFlags & ModulationFrame::ValidPitch) && frame.voiced &&
                            std::isfinite(frame.freqHz) && frame.freqHz > 0.0F &&
                            std::isfinite(frame.pitchConfidence) && frame.pitchConfidence >= 0.5F;
    observation.pitchConfidence = std::isfinite(frame.pitchConfidence)
                                      ? std::clamp<double>(frame.pitchConfidence, 0.0, 1.0)
                                      : 0.0;
    const bool validFeatures =
        validPitch && std::isfinite(frame.spectralCentroidHz) && frame.spectralCentroidHz > 0.0F &&
        std::isfinite(frame.spectralFlatness) && frame.spectralFlatness >= 0.0F &&
        frame.spectralFlatness <= 1.0F && std::isfinite(frame.hnrDb);
    if (sampleIndex >= 0 && validFeatures) {
        observation.registerResult = estimator.estimate(frame, effectiveMode, sampleIndex);
    } else {
        estimator.reset();
    }
    const auto label = observation.registerResult.label;
    if (hasChest && (effectiveMode == Mode::ManualChest ||
                     (effectiveMode == Mode::Auto && label == Label::Chest))) {
        observation.effectiveProfile = VoiceProfileIdentity::Chest;
        observation.profileApplied = true;
        observation.usingBaseBands = chestUsesBase;
    } else if (hasFalsetto && (effectiveMode == Mode::ManualFalsetto ||
                               (effectiveMode == Mode::Auto && label == Label::Falsetto))) {
        observation.effectiveProfile = VoiceProfileIdentity::Falsetto;
        observation.profileApplied = true;
        observation.usingBaseBands = falsettoUsesBase;
    }
    return observation;
}

VoiceProfileObservation VoiceProfileProjection::process(float *left, float *right,
                                                        const ModulationFrame &frame,
                                                        std::int64_t sampleIndex) noexcept {
    // This unprepared seam only accepts continuous per-sample evidence.
    if (previousSample_ == std::numeric_limits<std::int64_t>::max() ||
        sampleIndex != previousSample_ + 1)
        policy_.estimator.reset();
    previousSample_ = sampleIndex;
    const auto observation = policy_.observe(frame, sampleIndex);
    return applyObservation(left, right, observation);
}

VoiceProfileObservation
VoiceProfileProjection::applyObservation(float *left, float *right,
                                         VoiceProfileObservation observation) noexcept {
    if (policy_.enabled && left != nullptr && right != nullptr) {
        auto *eq = &baseEq_;
        if (observation.profileApplied)
            eq = observation.effectiveProfile == VoiceProfileIdentity::Chest ? &chestEq_
                                                                             : &falsettoEq_;
        // Keep each prepared detector/filter causal while unselected. Otherwise
        // returning to a profile revives state from an unrelated earlier region.
        const float dryLeft = *left, dryRight = *right;
        for (auto *prepared : {&baseEq_, &chestEq_, &falsettoEq_}) {
            if (prepared == eq)
                continue;
            float warmLeft = dryLeft, warmRight = dryRight;
            float *warmChannels[] = {&warmLeft, &warmRight};
            prepared->process(warmChannels, 2, 1);
        }
        float *channels[] = {left, right};
        eq->process(channels, 2, 1);
    }
    lastObservation_ = observation;
    return observation;
}

VoiceProfileObservation
VoiceProfileProjection::processPrepared(float *left, float *right,
                                        const VoiceProfileDecisionTimeline &timeline,
                                        std::int64_t sampleIndex) noexcept {
    return applyObservation(left, right, timeline.at(sampleIndex));
}

std::optional<VoiceProfileDecisionTimeline> VoiceProfileDecisionTimeline::build(
    VoiceProfileProjectionConfig config, const ModulationTimeline &timeline,
    std::uint64_t sourceRevision, std::uint64_t modulationRevision, std::size_t eventBudgetBytes) {
    if (!timeline.valid())
        return std::nullopt;
    return build(config, InMemoryModulationProvider(timeline),
                 {.sourceRevision = sourceRevision,
                  .settingsRevision = config.revision,
                  .sampleRate = timeline.sampleRate(),
                  .endSample = timeline.sourceLength(),
                  .modulation = modulationRevision},
                 eventBudgetBytes);
}

std::optional<VoiceProfileDecisionTimeline>
VoiceProfileDecisionTimeline::build(VoiceProfileProjectionConfig config,
                                    const ModulationControlProvider &features,
                                    const M5RenderIdentity &identity, std::size_t eventBudgetBytes,
                                    const std::atomic_bool *cancel) {
    const auto window = features.windowSize();
    const auto hop = features.hopSize();
    if (identity.sourceRevision == 0 || identity.modulation == 0 ||
        features.identity() != identity.modulation ||
        config.revision != identity.settingsRevision || config.sampleRate != identity.sampleRate ||
        features.sampleRate() != identity.sampleRate || identity.startSample < 0 ||
        identity.endSample < identity.startSample || window <= 0 || hop <= 0 ||
        identity.startSample > std::numeric_limits<std::int64_t>::max() - window ||
        features.sourceRange() != identity.endSample)
        return std::nullopt;
    const auto first = identity.startSample + window;
    const auto frameCount = first <= identity.endSample
                                ? 1 + static_cast<std::uint64_t>((identity.endSample - first) / hop)
                                : 0;
    if (features.firstFrameSample() != first || features.frameCount() != frameCount)
        return std::nullopt;
    // A stale measurement is unavailable to Auto, but does not remove the
    // independently authored bands from Manual or explicit sections.
    if (config.chest.sourceRevision != identity.sourceRevision)
        config.chest.calibrated = false;
    if (config.falsetto.sourceRevision != identity.sourceRevision)
        config.falsetto.calibrated = false;
    VoiceProfileProjection::DecisionPolicy policy{};
    if (!policy.prepare(config))
        return std::nullopt;

    VoiceProfileDecisionTimeline result;
    result.identity_ = identity;
    const auto cancelled = [&] { return cancel && cancel->load(std::memory_order_relaxed); };
    const auto visit = [&](auto &&emit) {
        auto current = policy;
        auto frame = ModulationFrame::neutral();
        auto nextFrame = first;
        std::uint64_t frameIndex = 0;
        for (auto start = identity.startSample; start < identity.endSample;) {
            if (cancelled())
                return false;
            if (start == nextFrame) {
                if (features.readFrameByIndex(frameIndex++, frame) != M5ControlStatus::Valid ||
                    frame.revision != identity.modulation || frame.frameIndex != start)
                    return false;
                nextFrame += std::min<std::int64_t>(hop, identity.endSample - nextFrame);
            }
            auto end = std::min(nextFrame, identity.endSample);
            if (!emit(current.observe(frame, start, &end)))
                return false;
            // If dwell expires exactly at end, the next span must confirm the
            // candidate. Only a deadline strictly inside this span is certain.
            if (const auto change = current.estimator.pendingChangeSample();
                change && *change < end)
                if (!emit(current.observe(frame, *change)))
                    return false;
            start = end;
        }
        return !cancelled();
    };

    const auto maxEvents = eventBudgetBytes / sizeof(VoiceProfileObservation);
    if (!visit([&](const VoiceProfileObservation &) {
            if (result.size_ == maxEvents)
                return false;
            ++result.size_;
            return true;
        }))
        return std::nullopt;
    if (result.size_ != 0) {
        result.events_.reset(new (std::nothrow) VoiceProfileObservation[result.size_]);
        if (!result.events_)
            return std::nullopt;
        std::size_t index = 0;
        if (!visit([&](const VoiceProfileObservation &event) {
                if (index == result.size_)
                    return false;
                result.events_[index++] = event;
                return true;
            }) ||
            index != result.size_)
            return std::nullopt;
    }
    return result;
}

VoiceProfileObservation VoiceProfileDecisionTimeline::at(std::int64_t sample) const noexcept {
    if (!events_ || sample < identity_.startSample || sample >= identity_.endSample)
        return {.sampleIndex = sample, .revision = identity_.settingsRevision};
    const auto first = events_.get();
    const auto next = std::upper_bound(first, first + size_, sample,
                                       [](auto position, const VoiceProfileObservation &event) {
                                           return position < event.sampleIndex;
                                       });
    auto observation = *(next - 1);
    observation.sampleIndex = sample;
    return observation;
}

std::size_t VoiceProfileDecisionTimeline::storageBytes() const noexcept {
    return events_ ? size_ * sizeof(VoiceProfileObservation) : 0;
}

} // namespace dsp::m5
