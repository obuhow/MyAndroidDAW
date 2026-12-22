#include "dsp/m5/VoiceProfileProjection.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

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

bool VoiceProfileProjection::usable(const VoiceProfile &profile) noexcept {
    return profile.present && VoiceProfile::validate(profile);
}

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

bool VoiceProfileProjection::prepare(const VoiceProfileProjectionConfig &config) noexcept {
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

    const bool chestAvailable = config.hasChest && usable(config.chest);
    const bool falsettoAvailable = config.hasFalsetto && usable(config.falsetto);
    enabled_ = config.enabled;
    mode_ = config.mode;
    sectionCount_ = config.sectionCount;
    sections_ = config.sections;
    revision_ = config.revision;
    hasChest_ = chestAvailable;
    hasFalsetto_ = falsettoAvailable;
    chestUsesBase_ = !hasChest_ || config.chest.dynamicBandCount == 0;
    falsettoUsesBase_ = !hasFalsetto_ || config.falsetto.dynamicBandCount == 0;
    estimator_ = RegisterEstimator(RegisterEstimator::Config{config.sampleRate});
    if (hasChest_)
        estimator_.setChestProfile(config.chest);
    if (hasFalsetto_)
        estimator_.setFalsettoProfile(config.falsetto);
    setBands(baseEq_, nullptr, config.baseBandCount, config.baseBands, config.sampleRate);
    setBands(chestEq_, hasChest_ ? &config.chest : nullptr, config.baseBandCount, config.baseBands,
             config.sampleRate);
    setBands(falsettoEq_, hasFalsetto_ ? &config.falsetto : nullptr, config.baseBandCount,
             config.baseBands, config.sampleRate);
    reset();
    return true;
}

void VoiceProfileProjection::reset() noexcept {
    estimator_.reset();
    baseEq_.reset();
    chestEq_.reset();
    falsettoEq_.reset();
    lastObservation_ = {};
    lastObservation_.revision = revision_;
    previousSample_ = -1;
    previousMode_ = mode_;
}

RegisterEstimator::Mode VoiceProfileProjection::modeAt(std::int64_t sample) const noexcept {
    // Upper bound by section start: bounded logarithmic lookup also works for
    // backwards seeks, without a mutable cursor or callback allocation.
    std::size_t first = 0, last = sectionCount_;
    while (first < last) {
        const auto middle = first + (last - first) / 2;
        if (sections_[middle].startSample <= sample)
            first = middle + 1;
        else
            last = middle;
    }
    if (first == 0 || sample >= sections_[first - 1].endSample)
        return mode_;
    return sections_[first - 1].profile == VoiceProfileIdentity::Chest
               ? RegisterEstimator::Mode::ManualChest
               : RegisterEstimator::Mode::ManualFalsetto;
}

std::size_t VoiceProfileProjection::allocatedBufferBytes() const noexcept {
    return baseEq_.allocatedBufferBytes() + chestEq_.allocatedBufferBytes() +
           falsettoEq_.allocatedBufferBytes();
}

VoiceProfileObservation VoiceProfileProjection::process(float *left, float *right,
                                                        const ModulationFrame &frame,
                                                        std::int64_t sampleIndex) noexcept {
    VoiceProfileObservation observation{};
    observation.sampleIndex = sampleIndex;
    observation.revision = revision_;
    if (!enabled_) {
        lastObservation_ = observation;
        return observation;
    }

    // This seam consumes a causal feature for each sample, not sparse points.
    // Gaps, repeated samples and backwards seeks cannot provide dwell evidence.
    const auto mode = modeAt(sampleIndex);
    if (mode != previousMode_ || sampleIndex < 0 ||
        previousSample_ == std::numeric_limits<std::int64_t>::max() ||
        sampleIndex != previousSample_ + 1)
        estimator_.reset();
    previousSample_ = sampleIndex;
    previousMode_ = mode;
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
        observation.registerResult = estimator_.estimate(frame, mode, sampleIndex);
    } else {
        estimator_.reset();
    }
    DynamicBiquadEQ *eq = &baseEq_;
    if (mode == RegisterEstimator::Mode::ManualChest && hasChest_) {
        observation.effectiveProfile = VoiceProfileIdentity::Chest;
        observation.profileApplied = true;
        observation.usingBaseBands = chestUsesBase_;
        eq = &chestEq_;
    } else if (mode == RegisterEstimator::Mode::ManualFalsetto && hasFalsetto_) {
        observation.effectiveProfile = VoiceProfileIdentity::Falsetto;
        observation.profileApplied = true;
        observation.usingBaseBands = falsettoUsesBase_;
        eq = &falsettoEq_;
    } else if (mode == RegisterEstimator::Mode::Auto &&
               observation.registerResult.label == RegisterEstimator::Result::Label::Chest &&
               hasChest_) {
        observation.effectiveProfile = VoiceProfileIdentity::Chest;
        observation.profileApplied = true;
        observation.usingBaseBands = chestUsesBase_;
        eq = &chestEq_;
    } else if (mode == RegisterEstimator::Mode::Auto &&
               observation.registerResult.label == RegisterEstimator::Result::Label::Falsetto &&
               hasFalsetto_) {
        observation.effectiveProfile = VoiceProfileIdentity::Falsetto;
        observation.profileApplied = true;
        observation.usingBaseBands = falsettoUsesBase_;
        eq = &falsettoEq_;
    }

    if (left != nullptr && right != nullptr) {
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

} // namespace dsp::m5
