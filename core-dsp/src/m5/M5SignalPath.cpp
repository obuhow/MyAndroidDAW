#include "dsp/m5/M5SignalPath.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace dsp::m5 {
namespace {

bool supportedRate(std::int32_t rate) noexcept { return rate == 44100 || rate == 48000; }

M5PathStatus streamStatus(const M5PreparedPcm &stream, std::int32_t rate) noexcept {
    if (stream.read == nullptr || stream.context == nullptr || stream.identity == 0)
        return M5PathStatus::Missing;
    if (stream.expectedIdentity != 0 && stream.identity != stream.expectedIdentity)
        return M5PathStatus::Stale;
    if (stream.sampleRate != rate || stream.startSample < 0 ||
        stream.endSample < stream.startSample)
        return M5PathStatus::Invalid;
    return M5PathStatus::Ready;
}

bool acceptable(M5ControlStatus status) noexcept {
    return status == M5ControlStatus::Valid || status == M5ControlStatus::Neutral;
}

M5PathStatus controlStatus(M5ControlStatus status) noexcept {
    switch (status) {
    case M5ControlStatus::Stale:
        return M5PathStatus::Stale;
    case M5ControlStatus::Corrupt:
        return M5PathStatus::Invalid;
    case M5ControlStatus::Cancelled:
        return M5PathStatus::Unavailable;
    case M5ControlStatus::Missing:
    case M5ControlStatus::Valid:
    case M5ControlStatus::Neutral:
        return M5PathStatus::Missing;
    }
    return M5PathStatus::Invalid;
}

M5PathStatus pcmStatus(M5PcmStatus status) noexcept {
    switch (status) {
    case M5PcmStatus::Ready:
        return M5PathStatus::Ready;
    case M5PcmStatus::Stale:
        return M5PathStatus::Stale;
    case M5PcmStatus::Invalid:
        return M5PathStatus::Invalid;
    case M5PcmStatus::Unavailable:
        return M5PathStatus::Unavailable;
    case M5PcmStatus::Missing:
        return M5PathStatus::Missing;
    }
    return M5PathStatus::Invalid;
}

float finite(float value) noexcept { return std::isfinite(value) ? value : 0.0F; }

} // namespace

bool M5SignalPath::prepare(const M5SignalPathConfig &config,
                           M5MetadataAllocator<float> allocator) noexcept {
    prepared_ = false;
    enabled_ = config.enabled;
    status_ = config.enabled ? M5PathStatus::Invalid : M5PathStatus::Disabled;
    if (!config.enabled) {
        for (auto *delay : {&bassDelay_, &reverbDelay_, &otherDelay_, &vocalDelay_, &wetDelay_})
            delay->prepare(0);
        modulation_ = nullptr;
        harmonic_ = nullptr;
        voiceDecisionTimeline_ = nullptr;
        tunedBass_ = {};
        tunedKeys_ = {};
        keysTail_ = {};
        keysRolesEnabled_ = false;
        bassProtection01_ = 1.0F;
        riffMaxCutDb_ = 0.0F;
        riffDuckDb_ = 0.0F;
        riffUnmasker_.setMode(UnmaskingMode::Off);
        bassUnmasker_.setMode(UnmaskingMode::Off);
        keysTailEnabled_ = false;
        featuresContext_ = nullptr;
        readFeatures_ = nullptr;
        totalLatency_ = 0;
        voiceProfileObservation_.publish({});
        return true;
    }
    if (!supportedRate(config.sampleRate))
        return false;

    sampleRate_ = config.sampleRate;
    projectSample_ = config.projectSample;
    initialSample_ = config.projectSample;
    modulationRevision_ = config.modulationRevision;
    harmonicRevision_ = config.harmonicRevision;
    modulation_ = config.modulation;
    harmonic_ = config.harmonic;
    voiceDecisionTimeline_ = config.voiceDecisionTimeline;
    voicePolicyEnabled_ = config.voiceProfile.enabled;
    tunedBass_ = config.tunedBass;
    tunedKeys_ = config.tunedKeys;
    keysTail_ = config.keysTail;
    requireModulation_ = config.requireModulation;
    requireHarmonic_ = config.requireHarmonic;
    requireTunedBass_ = config.requireTunedBass;
    requireTunedKeys_ = config.requireTunedKeys;
    keysTailEnabled_ = config.keysTailEnabled;
    keysRolesEnabled_ = config.keysRolesEnabled;
    bassProtection01_ = std::clamp(config.bassProtection01, 0.0F, 1.0F);
    riffMaxCutDb_ = std::clamp(config.riffMaxCutDb, 0.0F, 12.0F);
    riffDuckDb_ = std::clamp(config.riffDuckDb, 0.0F, 6.0F);
    riffUnmasker_.prepare(config.sampleRate);
    bassUnmasker_.prepare(config.sampleRate);
    riffUnmasker_.setMode(config.riffUnmaskMode);
    // Bass protection applies only to vocal-conditioned attenuation. Static
    // carve has no detector, so it is a Riff-only stage.
    bassUnmasker_.setMode(config.riffUnmaskMode == UnmaskingMode::SidechainDynamic
                              ? UnmaskingMode::SidechainDynamic
                              : UnmaskingMode::Off);
    if (config.riffUnmaskMode == UnmaskingMode::StaticCarve) {
        auto bands = config.riffStaticBands;
        const auto count = std::min(config.riffStaticBandCount, SidechainUnmasker::kMaxBands);
        for (std::size_t i = 0; i < count && keysRolesEnabled_; ++i) {
            bands[i].gainDb = std::max(bands[i].gainDb, -riffMaxCutDb_);
        }
        riffUnmasker_.setStaticBands(bands.data(), count);
    } else if (config.riffUnmaskMode == UnmaskingMode::SidechainDynamic) {
        auto bands = config.riffSidechainBands;
        const auto count = std::min(config.riffSidechainBandCount, SidechainUnmasker::kMaxBands);
        auto bassBands = bands;
        for (std::size_t i = 0; i < count; ++i) {
            bassBands[i].reductionScale *= 1.0F - bassProtection01_;
            if (keysRolesEnabled_)
                bands[i].maxReductionDb = std::max(bands[i].maxReductionDb, -riffMaxCutDb_);
        }
        bassUnmasker_.setSidechainBands(bassBands.data(), count);
        riffUnmasker_.setSidechainBands(bands.data(), count);
    }
    featuresContext_ = config.featuresContext;
    readFeatures_ = config.readFeatures;

    auto mirrorConfig = config.mirror;
    mirrorConfig.sampleRate = config.sampleRate;
    mirrorConfig.maxBlockFrames = kMaxFrames;
    mirror_.prepare(mirrorConfig.sampleRate, kMaxFrames);
    mirror_.setConfig(mirrorConfig);
    auto voiceProfileConfig = config.voiceProfile;
    voiceProfileConfig.sampleRate = config.sampleRate;
    if (!voiceProfile_.prepare(voiceProfileConfig)) {
        status_ = M5PathStatus::Invalid;
        return false;
    }
    const std::array profiles{&voiceProfileConfig.chest, &voiceProfileConfig.falsetto};
    const std::array available{voiceProfileConfig.hasChest, voiceProfileConfig.hasFalsetto};
    for (std::size_t i = 0; i < profiles.size(); ++i) {
        const auto count =
            voiceDecisionTimeline_ && voiceProfileConfig.enabled && available[i]
                ? std::min(profiles[i]->sidechainBandCount, SidechainUnmasker::kMaxBands)
                : 0;
        auto &bands = profileKeysBands_[i];
        std::copy_n(profiles[i]->sidechainBands.begin(), count, bands.begin());
        auto &riff = profileRiffUnmaskers_[i];
        auto &bass = profileBassUnmaskers_[i];
        riff.prepare(sampleRate_);
        bass.prepare(sampleRate_);
        riff.setMode(count != 0 ? UnmaskingMode::SidechainDynamic : UnmaskingMode::Off);
        bass.setMode(keysRolesEnabled_ && count != 0 ? UnmaskingMode::SidechainDynamic
                                                     : UnmaskingMode::Off);
        riff.setSidechainBands(bands.data(), count);
        bass.setSidechainBands(bands.data(), count);
    }

    auto breathConfig = config.breath;
    breathConfig.sampleRate = config.sampleRate;
    auto tremoloConfig = config.tremolo;
    tremoloConfig.sampleRate = config.sampleRate;
    auto detuneConfig = config.microDetune;
    detuneConfig.sampleRate = config.sampleRate;
    auto glueConfig = config.glue;
    glueConfig.sampleRate = config.sampleRate;
    auto resonatorConfig = config.resonator;
    resonatorConfig.sampleRate = config.sampleRate;
    auto selectorConfig = config.ghostSelector;
    selectorConfig.sampleRate = config.sampleRate;
    auto ghostConfig = config.ghost;
    ghostConfig.sampleRate = config.sampleRate;
    ghostEnabled_ = ghostConfig.enabled;
    ghostVocalHop_ = modulation_ ? std::clamp(modulation_->hopSize(), 1, 512) : 512;
    ghostHarmonicHop_ = harmonic_ ? std::clamp(harmonic_->hopSize(), 1, 512) : 512;
    ghostCenter_.setConfig(
        {.sampleRate = config.sampleRate, .hopSize = ghostVocalHop_, .follow = 0.0});

    if (!breath_.prepare(breathConfig) || !tremolo_.prepare(tremoloConfig) ||
        !microDetune_.prepare(detuneConfig) || !glue_.prepare(glueConfig) ||
        !resonator_.prepare(resonatorConfig) || !selector_.prepare(selectorConfig) ||
        !ghost_.prepare(ghostConfig)) {
        status_ = M5PathStatus::Invalid;
        return false;
    }

    const auto microLatency = static_cast<std::int64_t>(microDetune_.latencySamples());
    for (auto *delay : {&bassDelay_, &reverbDelay_, &otherDelay_, &vocalDelay_, &wetDelay_}) {
        if (!delay->prepare(microLatency, kMaxFrames, allocator)) {
            prepare(M5SignalPathConfig{});
            status_ = M5PathStatus::Unavailable;
            return false;
        }
    }
    totalLatency_ = microLatency + glue_.latencySamples();
    selector_.setRevisions(modulationRevision_, harmonicRevision_);
    ghost_.setRevision(modulationRevision_);
    resonator_.setRevision(harmonicRevision_);
    breath_.setRevision(modulationRevision_);
    tremolo_.setRevision(modulationRevision_);
    mirror_.setRevision(modulationRevision_);
    reset();
    prepared_ = true;

    const bool controlsReady =
        (!requireModulation_ || (modulation_ != nullptr && modulationRevision_ != 0 &&
                                 modulation_->identity() == modulationRevision_ &&
                                 modulation_->sampleRate() == sampleRate_)) &&
        (!requireHarmonic_ ||
         (harmonic_ != nullptr && harmonicRevision_ != 0 &&
          harmonic_->identity() == harmonicRevision_ && harmonic_->sampleRate() == sampleRate_));
    const auto bassStatus =
        requireTunedBass_ ? streamStatus(tunedBass_, sampleRate_) : M5PathStatus::Ready;
    const auto keysStatus =
        requireTunedKeys_ ? streamStatus(tunedKeys_, sampleRate_) : M5PathStatus::Ready;
    const auto tailStatus =
        keysTailEnabled_ ? streamStatus(keysTail_, sampleRate_) : M5PathStatus::Ready;
    status_ = controlsReady && bassStatus == M5PathStatus::Ready &&
                      keysStatus == M5PathStatus::Ready && tailStatus == M5PathStatus::Ready
                  ? M5PathStatus::Ready
                  : (!controlsReady                      ? M5PathStatus::Missing
                     : bassStatus != M5PathStatus::Ready ? bassStatus
                     : keysStatus != M5PathStatus::Ready ? keysStatus
                                                         : tailStatus);
    return true;
}

void M5SignalPath::reset() noexcept {
    bassUnmasker_.reset();
    riffUnmasker_.reset();
    for (auto &unmasker : profileBassUnmaskers_)
        unmasker.reset();
    for (auto &unmasker : profileRiffUnmaskers_)
        unmasker.reset();
    mirror_.reset();
    voiceProfile_.reset();
    voiceProfileObservation_.publish(voiceProfile_.lastObservation());
    breath_.reset();
    tremolo_.reset();
    microDetune_.reset();
    glue_.reset();
    resonator_.reset();
    selector_.reset();
    ghostCenter_.reset();
    nextGhostPitchSample_ = -1;
    ghostCenterNote_ = -1;
    ghost_.reset();
    bassDelay_.reset();
    reverbDelay_.reset();
    otherDelay_.reset();
    vocalDelay_.reset();
    wetDelay_.reset();
    modulationFrame_.reset();
    harmonicFrame_.reset();
    modulationFrames_.fill(ModulationFrame::neutral());
    harmonicFrames_.fill(HarmonicContextFrame{});
    projectSample_ = initialSample_;
    postRoll_ = false;
}

std::size_t M5SignalPath::preparedBytes() const noexcept {
    return sizeof(*this) + voiceProfile_.allocatedBufferBytes();
}

bool M5SignalPath::hasValidBlockCoordinates(std::size_t frames) const noexcept {
    return frames > 0 && frames <= kMaxFrames && projectSample_ >= 0 &&
           projectSample_ <=
               std::numeric_limits<std::int64_t>::max() - static_cast<std::int64_t>(frames);
}

M5PathStatus M5SignalPath::preflight(std::size_t frames) const noexcept {
    if (!prepared_ || !enabled_)
        return M5PathStatus::Disabled;
    if (status_ != M5PathStatus::Ready)
        return status_;
    if (!hasValidBlockCoordinates(frames))
        return M5PathStatus::Invalid;
    if (postRoll_)
        return M5PathStatus::Ready;
    const auto sample = projectSample_;
    const auto end = sample + static_cast<std::int64_t>(frames);
    if (requireTunedBass_ && (sample < tunedBass_.startSample || end > tunedBass_.endSample))
        return M5PathStatus::Missing;
    if (requireTunedKeys_ && (sample < tunedKeys_.startSample || end > tunedKeys_.endSample))
        return M5PathStatus::Missing;
    if (keysTailEnabled_ && (sample < keysTail_.startSample || end > keysTail_.endSample))
        return M5PathStatus::Missing;
    if (requireModulation_ &&
        (modulation_ == nullptr || modulation_->identity() != modulationRevision_ ||
         modulation_->sampleRate() != sampleRate_))
        return M5PathStatus::Stale;
    if (requireModulation_ && (modulation_->sourceRange() < 0 || end > modulation_->sourceRange()))
        return M5PathStatus::Missing;
    if (requireHarmonic_ && (harmonic_ == nullptr || harmonic_->identity() != harmonicRevision_ ||
                             harmonic_->sampleRate() != sampleRate_))
        return M5PathStatus::Stale;
    if (requireHarmonic_ && (harmonic_->sourceRange() < 0 || end > harmonic_->sourceRange()))
        return M5PathStatus::Missing;
    return M5PathStatus::Ready;
}

void M5SignalPath::processKeysUnmasking(float *left, float *right, std::size_t frames,
                                        SidechainUnmasker &base, bool bass,
                                        std::span<const VoiceProfileWeights> voiceMix,
                                        float styleAmount) noexcept {
    auto &profiles = bass ? profileBassUnmaskers_ : profileRiffUnmaskers_;
    const bool useBase = base.mode() != UnmaskingMode::Off;
    const bool useProfiles = !voiceMix.empty() && (profiles[0].mode() != UnmaskingMode::Off ||
                                                   profiles[1].mode() != UnmaskingMode::Off);
    if (!useBase && !useProfiles)
        return;
    // The prepared PCM inputs have already been copied into the dry buses.
    // Reuse their buffers for the common dry input and base output.
    for (std::size_t i = 0; i < frames; ++i) {
        pcm_[2 * i] = left[i];
        pcm_[2 * i + 1] = right[i];
        scratchC_[2 * i] = vocalKeyL_[i];
        scratchC_[2 * i + 1] = vocalKeyR_[i];
    }
    if (useProfiles)
        std::copy_n(pcm_.data(), 2 * frames, keysPcm_.data());
    if (useBase)
        base.processStereoInPlace(scratchC_.data(), pcm_.data(), frames);
    for (std::size_t i = 0; i < frames; ++i) {
        left[i] = pcm_[2 * i];
        right[i] = pcm_[2 * i + 1];
    }
    if (!useProfiles)
        return;
    for (std::size_t profile = 0; profile < profiles.size(); ++profile) {
        auto &unmasker = profiles[profile];
        if (unmasker.mode() == UnmaskingMode::Off)
            continue;
        auto scaled = profileKeysBands_[profile];
        const auto scale = bass ? styleAmount * (1.0F - bassProtection01_) : styleAmount;
        const auto count = unmasker.sidechainBandCount();
        for (std::size_t band = 0; band < count; ++band) {
            if (!bass && keysRolesEnabled_)
                scaled[band].maxReductionDb = std::max(scaled[band].maxReductionDb, -riffMaxCutDb_);
            scaled[band].reductionScale *= scale;
        }
        unmasker.updateSidechainBands(scaled.data(), count);
        std::copy_n(keysPcm_.data(), 2 * frames, scratchB_.data());
        unmasker.processStereoInPlace(scratchC_.data(), scratchB_.data(), frames);
        for (std::size_t i = 0; i < frames; ++i) {
            const auto weight = voiceMix[i][profile];
            left[i] += weight * (scratchB_[2 * i] - pcm_[2 * i]);
            right[i] += weight * (scratchB_[2 * i + 1] - pcm_[2 * i + 1]);
        }
    }
}

M5PathStatus M5SignalPath::process(float *bassL, float *bassR, float *riffL, float *riffR,
                                   const float *vocalL, const float *vocalR, const float *vocalKeyL,
                                   const float *vocalKeyR, float *otherL, float *otherR,
                                   float *wetL, float *wetR, float *masterL, float *masterR,
                                   std::size_t frames, bool vocalProfileRendered,
                                   std::span<const VoiceProfileWeights> voiceMix, float styleAmount,
                                   ReverbStyleRamp keysWetGain) noexcept {
    const auto initial = preflight(frames);
    if (initial != M5PathStatus::Ready)
        return initial;
    if (bassL == nullptr || bassR == nullptr || riffL == nullptr || riffR == nullptr ||
        vocalL == nullptr || vocalR == nullptr || vocalKeyL == nullptr || vocalKeyR == nullptr ||
        otherL == nullptr || otherR == nullptr || wetL == nullptr || wetR == nullptr ||
        masterL == nullptr || masterR == nullptr ||
        (!voiceMix.empty() && voiceMix.size() != frames))
        return M5PathStatus::Invalid;

    for (std::size_t i = 0; i < frames; ++i) {
        const auto sample = projectSample_ + static_cast<std::int64_t>(i);
        if (requireModulation_ && !postRoll_) {
            auto &frame = modulationFrames_[i];
            const auto state = modulation_->lookupAtSample(sample, frame);
            if (!acceptable(state) ||
                (state == M5ControlStatus::Valid && frame.revision != modulationRevision_)) {
                return controlStatus(state);
            }
        } else {
            modulationFrames_[i] = ModulationFrame::neutral();
        }
        if (requireHarmonic_ && !postRoll_) {
            auto &frame = harmonicFrames_[i];
            const auto state = harmonic_->lookupAtSample(sample, frame);
            if (!acceptable(state) ||
                (state == M5ControlStatus::Valid && frame.revision != harmonicRevision_)) {
                return controlStatus(state);
            }
        } else {
            harmonicFrames_[i] = {};
        }
    }

    if (postRoll_) {
        std::fill_n(pcm_.data(), 2 * frames, 0.0F);
        std::fill_n(keysPcm_.data(), 2 * frames, 0.0F);
        std::fill_n(tailPcm_.data(), 2 * frames, 0.0F);
    } else if (requireTunedBass_) {
        const auto state =
            tunedBass_.read(tunedBass_.context, projectSample_, {pcm_.data(), 2 * frames});
        if (state != M5PcmStatus::Ready)
            return pcmStatus(state);
    }
    if (!postRoll_ && requireTunedKeys_) {
        const auto state =
            tunedKeys_.read(tunedKeys_.context, projectSample_, {keysPcm_.data(), 2 * frames});
        if (state != M5PcmStatus::Ready)
            return pcmStatus(state);
    }
    if (keysTailEnabled_ && !postRoll_) {
        const auto state =
            keysTail_.read(keysTail_.context, projectSample_, {tailPcm_.data(), 2 * frames});
        if (state != M5PcmStatus::Ready)
            return pcmStatus(state);
    } else {
        std::fill_n(scratchC_.data(), 2 * frames, 0.0F);
    }

    std::copy_n(vocalL, frames, vocalLeft_.data());
    std::copy_n(vocalR, frames, vocalRight_.data());
    std::copy_n(vocalKeyL, frames, vocalKeyL_.data());
    std::copy_n(vocalKeyR, frames, vocalKeyR_.data());
    for (std::size_t i = 0; i < frames; ++i) {
        // Bass remains the caller bus. Authored MicroTuner replaces only the
        // eligible Keys/Riff bus; genuine Bass tracks never enter this path.
        if (requireTunedBass_) {
            bassL[i] = finite(pcm_[2 * i]);
            bassR[i] = finite(pcm_[2 * i + 1]);
        }
        if (requireTunedKeys_) {
            scratchA_[i] = finite(keysPcm_[2 * i]);
            scratchA_[kMaxFrames + i] = finite(keysPcm_[2 * i + 1]);
        } else {
            scratchA_[i] = finite(riffL[i]);
            scratchA_[kMaxFrames + i] = finite(riffR[i]);
        }
    }

    if (usesSplitKeysBass())
        processKeysUnmasking(bassL, bassR, frames, bassUnmasker_, true, voiceMix, styleAmount);
    processKeysUnmasking(scratchA_.data(), scratchA_.data() + kMaxFrames, frames, riffUnmasker_,
                         false, voiceMix, styleAmount);

    mirror_.setRevision(modulationRevision_);
    VoiceProfileObservation voiceObservation;
    for (std::size_t i = 0; i < frames; ++i) {
        const auto &modulation = modulationFrames_[i];
        if (modulationFrame_ != modulation.frameIndex) {
            breath_.updateContext(modulation);
            tremolo_.updateContext(modulation);
            // After a reset, use the causal frame at the new project position
            // to anchor phase. Later context changes keep continuous phase.
            if (!modulationFrame_)
                tremolo_.anchorProjectPhase(projectSample_ + static_cast<std::int64_t>(i));
            modulationFrame_ = modulation.frameIndex;
        }
        TimbralFeatures features{.revision = modulation.revision};
        const auto sample = projectSample_ + static_cast<std::int64_t>(i);
        if (vocalProfileRendered)
            voiceObservation = preparedVoiceAt(i);
        else if (voiceDecisionTimeline_ != nullptr)
            voiceObservation = voiceProfile_.processPrepared(
                vocalLeft_.data() + i, vocalRight_.data() + i, *voiceDecisionTimeline_, sample);
        else
            voiceObservation = voiceProfile_.process(vocalLeft_.data() + i, vocalRight_.data() + i,
                                                     modulation, sample);
        const bool hasFeatureCallback = readFeatures_ != nullptr && featuresContext_ != nullptr;
        if (voicePolicyEnabled_ && !hasFeatureCallback) {
            features.balance = voiceObservation.registerResult.balance;
            features.activity = voiceObservation.registerResult.activity;
        } else if (!voicePolicyEnabled_ &&
                   (modulation.validFlags & ModulationFrame::ValidEnvelope) &&
                   std::isfinite(modulation.vocalEnvelope)) {
            features.activity = std::clamp<double>(modulation.vocalEnvelope, 0.0, 1.0);
        }
        if (hasFeatureCallback)
            (void)readFeatures_(featuresContext_, modulation, features);
        if (keysRolesEnabled_ && riffDuckDb_ > 0.0F &&
            (modulation.validFlags & ModulationFrame::ValidEnvelope) &&
            std::isfinite(modulation.vocalEnvelope)) {
            const auto envelope = std::clamp<double>(modulation.vocalEnvelope, 0.0, 1.0);
            const auto riffDb = -riffDuckDb_ * envelope;
            const auto riffGain = static_cast<float>(std::pow(10.0, riffDb / 20.0));
            scratchA_[i] *= riffGain;
            scratchA_[kMaxFrames + i] *= riffGain;
            const auto bassDb = riffDb * (1.0F - bassProtection01_);
            const auto bassGain = static_cast<float>(std::pow(10.0, bassDb / 20.0));
            bassL[i] *= bassGain;
            bassR[i] *= bassGain;
        }
        mirror_.process(&scratchA_[i], &scratchA_[kMaxFrames + i], 1, features);
        // The processor overload accepts planar pointers and advances its state one sample.
        breath_.process(&scratchA_[i], &scratchA_[kMaxFrames + i], &scratchB_[i],
                        &scratchB_[kMaxFrames + i], 1);
        tremolo_.process(&scratchB_[i], &scratchB_[kMaxFrames + i], &scratchC_[i],
                         &scratchC_[kMaxFrames + i], 1);
    }
    microDetune_.process(scratchC_.data(), scratchC_.data() + kMaxFrames, scratchA_.data(),
                         scratchA_.data() + kMaxFrames, frames);

    resonator_.setRevision(harmonicRevision_);
    for (std::size_t i = 0; i < frames; ++i) {
        const auto sample = projectSample_ + static_cast<std::int64_t>(i);
        const auto &modulation = modulationFrames_[i];
        const auto &harmonic = harmonicFrames_[i];
        if (harmonicFrame_ != harmonic.frameIndex) {
            harmonicFrame_ = harmonic.frameIndex;
            resonator_.updateContext(harmonic, sample);
        }
        wetLeft_[i] = 0.0F;
        wetRight_[i] = 0.0F;
        resonator_.process(vocalKeyL_.data() + i, vocalKeyR_.data() + i, wetLeft_.data() + i,
                           wetRight_.data() + i, 1);
        if (ghostEnabled_) {
            const auto remaining = std::numeric_limits<std::int64_t>::max() - sample;
            if (modulation.frameIndex == sample || sample >= nextGhostPitchSample_) {
                const bool current =
                    modulation.frameIndex == sample && modulation.revision == modulationRevision_;
                const int note = current && (modulation.validFlags & ModulationFrame::ValidPitch)
                                     ? modulation.midiNote
                                     : -1;
                // The prior note's filter history cannot establish the new note's center.
                if (note != ghostCenterNote_) {
                    ghostCenter_.reset();
                    ghostCenterNote_ = note;
                }
                ghostCenter_.update(current ? modulation : ModulationFrame::neutral(), sample);
                const auto hop = std::min<std::int64_t>(ghostVocalHop_, remaining);
                nextGhostPitchSample_ = sample + hop;
                if (current) {
                    selector_.updateVocal(modulation, sample, static_cast<int>(hop),
                                          {modulation.revision, modulation.midiNote,
                                           ghostCenter_.filteredResidual(),
                                           ghostCenter_.acquired() && ghostCenter_.validPitch()});
                }
            }
            if (harmonic.frameIndex == sample) {
                const auto hop = std::min<std::int64_t>(ghostHarmonicHop_, remaining);
                selector_.updateContext(harmonic, sample, sample + hop);
            }
            const float harmony = ghost_.tick(selector_.tick(sample));
            wetLeft_[i] += harmony;
            wetRight_[i] += harmony;
        }
        if (keysTailEnabled_) {
            const float gain = keysWetGain.advance();
            wetLeft_[i] += tailPcm_[2 * i] * gain;
            wetRight_[i] += tailPcm_[2 * i + 1] * gain;
        }
        wetL[i] = wetLeft_[i];
        wetR[i] = wetRight_[i];
    }

    bassDelay_.process(bassL, bassR, delayedBassL_.data(), delayedBassR_.data(),
                       static_cast<std::int32_t>(frames));
    otherDelay_.process(otherL, otherR, delayedOtherL_.data(), delayedOtherR_.data(),
                        static_cast<std::int32_t>(frames));
    vocalDelay_.process(vocalLeft_.data(), vocalRight_.data(), vocalLeft_.data(),
                        vocalRight_.data(), static_cast<std::int32_t>(frames));
    wetDelay_.process(wetL, wetR, delayedWetL_.data(), delayedWetR_.data(),
                      static_cast<std::int32_t>(frames));
    // The riff stream already contains MicroDetune's declared delay.
    for (std::size_t i = 0; i < frames; ++i) {
        masterL[i] =
            delayedBassL_[i] + scratchA_[i] + delayedOtherL_[i] + vocalLeft_[i] + delayedWetL_[i];
        masterR[i] = delayedBassR_[i] + scratchA_[kMaxFrames + i] + delayedOtherR_[i] +
                     vocalRight_[i] + delayedWetR_[i];
    }
    if (frames != 0)
        voiceProfileObservation_.publish(voiceObservation);
    projectSample_ += static_cast<std::int64_t>(frames);
    return M5PathStatus::Ready;
}

void M5SignalPath::alignReverbReturn(float *stereo, std::size_t frames) noexcept {
    if (stereo == nullptr || frames > kMaxFrames || reverbDelay_.delay() == 0)
        return;
    for (std::size_t i = 0; i < frames; ++i) {
        wetOutL_[i] = stereo[2 * i];
        wetOutR_[i] = stereo[2 * i + 1];
    }
    reverbDelay_.process(wetOutL_.data(), wetOutR_.data(), wetOutL_.data(), wetOutR_.data(),
                         static_cast<std::int32_t>(frames));
    for (std::size_t i = 0; i < frames; ++i) {
        stereo[2 * i] = wetOutL_[i];
        stereo[2 * i + 1] = wetOutR_[i];
    }
}

void M5SignalPath::processGlue(float *left, float *right, std::size_t frames) noexcept {
    if (left != nullptr && right != nullptr && frames <= kMaxFrames)
        glue_.process(left, right, left, right, frames);
}

void M5SignalPath::processGlueInterleaved(float *stereo, std::size_t frames) noexcept {
    if (stereo == nullptr || frames > kMaxFrames)
        return;
    for (std::size_t i = 0; i < frames; ++i) {
        masterOutL_[i] = stereo[2 * i];
        masterOutR_[i] = stereo[2 * i + 1];
    }
    processGlue(masterOutL_.data(), masterOutR_.data(), frames);
    for (std::size_t i = 0; i < frames; ++i) {
        stereo[2 * i] = masterOutL_[i];
        stereo[2 * i + 1] = masterOutR_[i];
    }
}

M5PathStatus M5SignalPath::processInterleaved(float *bass, float *riff, const float *vocal,
                                              const float *vocalKey, float *other, float *wet,
                                              float *master, std::size_t frames,
                                              bool vocalProfileRendered,
                                              std::span<const VoiceProfileWeights> voiceMix,
                                              float styleAmount,
                                              ReverbStyleRamp keysWetGain) noexcept {
    if (frames > kMaxFrames || bass == nullptr || riff == nullptr || vocal == nullptr ||
        vocalKey == nullptr || other == nullptr || wet == nullptr || master == nullptr)
        return M5PathStatus::Invalid;
    const auto initial = preflight(frames);
    if (initial != M5PathStatus::Ready)
        return initial;
    for (std::size_t i = 0; i < frames; ++i) {
        bassL_[i] = bass[2 * i];
        bassR_[i] = bass[2 * i + 1];
        riffL_[i] = riff[2 * i];
        riffR_[i] = riff[2 * i + 1];
        vocalInL_[i] = vocal[2 * i];
        vocalInR_[i] = vocal[2 * i + 1];
        vocalKeyL_[i] = vocalKey[2 * i];
        vocalKeyR_[i] = vocalKey[2 * i + 1];
        otherL_[i] = other[2 * i];
        otherR_[i] = other[2 * i + 1];
    }
    const auto state = process(bassL_.data(), bassR_.data(), riffL_.data(), riffR_.data(),
                               vocalInL_.data(), vocalInR_.data(), vocalKeyL_.data(),
                               vocalKeyR_.data(), otherL_.data(), otherR_.data(), wetOutL_.data(),
                               wetOutR_.data(), masterOutL_.data(), masterOutR_.data(), frames,
                               vocalProfileRendered, voiceMix, styleAmount, keysWetGain);
    if (state != M5PathStatus::Ready)
        return state;
    for (std::size_t i = 0; i < frames; ++i) {
        wet[2 * i] = wetOutL_[i];
        wet[2 * i + 1] = wetOutR_[i];
        master[2 * i] = masterOutL_[i];
        master[2 * i + 1] = masterOutR_[i];
    }
    return state;
}

} // namespace dsp::m5
