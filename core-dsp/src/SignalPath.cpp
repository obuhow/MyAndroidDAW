#include "dsp/SignalPath.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace dsp {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr auto kUnspecifiedTrack = static_cast<std::size_t>(-1);

std::size_t stateIndex(const SignalPathTrack &track, std::size_t position) noexcept {
    for (const auto index :
         {track.trackIndex, track.trackId, track.trackSlot, track.stableTrackIndex, track.id}) {
        if (index != kUnspecifiedTrack) {
            return index;
        }
    }
    return position;
}

struct PanGains {
    float left;
    float right;
};

inline PanGains computePanGains(float pan) noexcept {
    pan = std::clamp(pan, -1.0f, 1.0f);
    const float theta = (pan + 1.0f) * kPi / 4.0f;
    return {std::cos(theta), std::sin(theta)};
}

// Peak level of one track block in dBFS. Mono scratch is packed, stereo scratch is
// interleaved, exactly like the copies made in process().
inline float blockPeakDb(const float *data, std::size_t frames, std::uint32_t channels) noexcept {
    if (data == nullptr || frames == 0) {
        return -120.0f;
    }
    const std::size_t count = (channels == 1) ? frames : frames * 2;
    float peak = 0.0f;
    for (std::size_t i = 0; i < count; ++i) {
        peak = std::max(peak, std::fabs(data[i]));
    }
    return peak > 0.0f ? 20.0f * std::log10(peak) : -120.0f;
}

} // namespace

void SignalPath::prepare(double sampleRate) {
    m5Configured_ = false;
    m5PreparedVoice_ = false;
    m5Status_ = m5::M5PathStatus::Disabled;
    m5Path_ = std::make_unique<m5::M5SignalPath>();
    m5Path_->prepare(m5::M5SignalPathConfig{});
    sampleRate_ = sampleRate;
    limiter_.prepare(sampleRate);
    smartReverb_.prepare(sampleRate);
    stereoReverb_.prepare(sampleRate);
    unmasker_.prepare(sampleRate);

    for (auto &state : trackStates_) {
        state.vocalEq.prepare(sampleRate, kMaxFrames);
        for (auto &eq : state.voiceProfileEq)
            eq.prepare(sampleRate, kMaxFrames);
        state.channelEq.prepare(sampleRate);
        state.profileChannelEq.prepare(sampleRate);
    }

    for (auto &buf : trackScratch_) {
        buf.assign(2 * kMaxFrames, 0.0f);
    }
    vocalBus_.assign(2 * kMaxFrames, 0.0f);
    m5VocalBus_.assign(2 * kMaxFrames, 0.0f);
    m5VocalScratch_.assign(2 * kMaxFrames, 0.0f);
    profileScratch_.assign(2 * kMaxFrames, 0.0f);
    keysBus_.assign(2 * kMaxFrames, 0.0f);
    keysBassBus_.assign(2 * kMaxFrames, 0.0f);
    keysRiffBus_.assign(2 * kMaxFrames, 0.0f);
    otherBus_.assign(2 * kMaxFrames, 0.0f);
    m5OtherBus_.assign(2 * kMaxFrames, 0.0f);
    sendBuffer_.assign(2 * kMaxFrames, 0.0f);
    keysSendBuffer_.assign(2 * kMaxFrames, 0.0f);
    m5WetBuffer_.assign(2 * kMaxFrames, 0.0f);
    vocalKey_.assign(2 * kMaxFrames, 0.0f);

    // 10 ms linear gate: long enough to hide a solo/mute step, short enough to feel
    // immediate. The step is per sample and is recomputed only on prepare().
    const double safeRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    gateRampStep_ = static_cast<float>(1.0 / (0.010 * safeRate));

    // One-pole coefficient for the per-frame SmartReverb wet ramp (10 ms).
    reverbRampCoeff_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.010 * safeRate)));
    styleAmount_ = 1.0f;

    // Reopening output reuses this graph and consumes the stopped FX reset.
    // Preparing at the same rate alone does not clear limiter or filter history.
    reset();
    prepared_ = true;
}

bool SignalPath::configureM5(const m5::M5SignalPathConfig &config,
                             m5::M5MetadataAllocator<float> allocator) {
    if (!prepared_)
        return false;
    if (m5Path_ == nullptr)
        return false;
    const bool prepared = m5Path_->prepare(config, allocator);
    m5Status_ = m5Path_->status();
    m5Configured_ = prepared && m5Status_ == m5::M5PathStatus::Ready;
    m5PreparedVoice_ =
        m5Configured_ && config.voiceProfile.enabled && config.voiceDecisionTimeline != nullptr;
    if (m5PreparedVoice_) {
        const auto &voice = config.voiceProfile;
        for (auto &state : trackStates_) {
            state.voiceProfileEq[0].setBands(voice.chest.dynamicBands.data(),
                                             voice.hasChest ? voice.chest.dynamicBandCount : 0);
            state.voiceProfileEq[1].setBands(voice.falsetto.dynamicBands.data(),
                                             voice.hasFalsetto ? voice.falsetto.dynamicBandCount
                                                               : 0);
        }
    }
    if (m5Configured_)
        m5FallbackLatched_ = false;
    return prepared;
}

void SignalPath::detachM5() noexcept {
    m5Configured_ = false;
    m5PreparedVoice_ = false;
    m5Status_ = m5::M5PathStatus::Disabled;
    if (m5Path_ != nullptr)
        m5Path_->prepare(m5::M5SignalPathConfig{});
}

void SignalPath::setM5BlockEnabled(bool enabled) noexcept {
    m5Configured_ = enabled && m5Path_ != nullptr && m5Path_->status() == m5::M5PathStatus::Ready;
    if (!m5FallbackLatched_)
        m5Status_ = m5Configured_ ? m5::M5PathStatus::Ready : m5::M5PathStatus::Disabled;
    if (m5Path_ != nullptr)
        m5Path_->setEnabled(m5Configured_);
}

void SignalPath::setSilenceThresholdDb(float db) noexcept {
    if (!std::isfinite(db)) {
        db = -50.0f;
    }
    silenceThresholdDb_ = std::clamp(db, -120.0f, 0.0f);
}

void SignalPath::TrackState::reset(std::size_t newOwner) noexcept {
    vocalEq.setBands(nullptr, 0);
    vocalEq.reset();
    for (auto &eq : voiceProfileEq)
        eq.reset();
    channelEq.reset();
    profileChannelEq.reset();
    hasEqParams = false;
    owner = newOwner;
    gateGain = 1.0f;
    wasPresent = false;
    detectorChannels = 0;
    profileChannels = 0;
    for (auto &band : dynamicReductionDb) {
        band.fill(0.0f);
    }
}

void SignalPath::reset() noexcept {
    vocalKeyFrames_ = 0;
    lastMasterGainReductionDb_ = 0.0f;
    lastUnmaskReductionDb_ = 0.0f;
    for (auto &band : lastDynamicReductionDb_) {
        band.fill(0.0f);
    }
    lastUnmaskReductionDbPerBand_.fill(0.0f);
    keysStyleProcessed_ = false;
    limiter_.reset();
    smartReverb_.reset();
    stereoReverb_.reset();
    unmasker_.reset();
    for (auto &state : trackStates_) {
        state.reset(kUnspecifiedTrack);
    }
    if (m5Path_ != nullptr)
        m5Path_->reset();
    reverbStyleGain_ = 1.0f;
    styleAmountPrimed_ = false;
}

void SignalPath::process(std::span<const SignalPathTrack> tracks, float *outStereo,
                         std::size_t numFrames, float masterGain,
                         const MasterLimiterParams &limiterParams,
                         const SmartReverbParams &reverbParams, float styleIntensity,
                         bool styleBypass) noexcept {
    if (outStereo == nullptr || numFrames == 0) {
        return;
    }
    if (numFrames > kMaxFrames) {
        numFrames = kMaxFrames;
    }
    const std::size_t sampleCount = 2 * numFrames;
    if (!prepared_ || (m5Configured_ && !m5Path_->hasValidBlockCoordinates(numFrames))) {
        std::fill_n(outStereo, sampleCount, 0.0f);
        return;
    }

    tapFrames_ = 0;

    const std::size_t nTracks = tracks.size();
    const std::size_t n = std::min(nTracks, kMaxTracks);
    // Style amount is a block-rate control: it scales every preset cut and is applied
    // here, at the block boundary, without touching the detector/envelope state. A/B
    // bypass simply targets 0; both paths are smoothed with a one-pole 10 ms so a
    // switch never steps the signal. The first block after prepare/reset snaps to the
    // target (the same block-exact behaviour as the intensity scaling before).
    const float clampedIntensity =
        std::isfinite(styleIntensity) ? std::clamp(styleIntensity, 0.0f, 2.0f) : 1.0f;
    const float styleTarget = styleBypass ? 0.0f : clampedIntensity;
    if (!styleAmountPrimed_) {
        styleAmount_ = styleTarget;
        styleAmountPrimed_ = true;
    } else {
        const double safeRate = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;
        const float blockSeconds = static_cast<float>(static_cast<double>(numFrames) / safeRate);
        const float coeff = 1.0f - std::exp(-blockSeconds / 0.010f);
        styleAmount_ += (styleTarget - styleAmount_) * std::clamp(coeff, 0.0f, 1.0f);
        if (std::abs(styleTarget - styleAmount_) < 1.0e-4f) {
            styleAmount_ = styleTarget;
        }
    }
    const float intensity = styleAmount_;
    const bool usePreparedVoice = m5PreparedVoice_ && m5Configured_ && !m5FallbackLatched_;
    if (usePreparedVoice) {
        std::fill_n(m5VocalBus_.data(), sampleCount, 0.0F);
        for (std::size_t frame = 0; frame < numFrames; ++frame) {
            const auto voice = m5Path_->preparedVoiceAt(frame);
            voiceEqSelection_[frame] =
                !voice.usingBaseBands
                    ? (voice.effectiveProfile == m5::VoiceProfileIdentity::Chest ? 0 : 1)
                    : -1;
        }
    }

    std::fill_n(vocalKey_.data(), sampleCount, 0.0f);
    vocalKeyFrames_ = numFrames;
    std::fill_n(vocalBus_.data(), sampleCount, 0.0f);
    std::fill_n(keysBus_.data(), sampleCount, 0.0f);
    std::fill_n(keysBassBus_.data(), sampleCount, 0.0f);
    std::fill_n(keysRiffBus_.data(), sampleCount, 0.0f);
    std::fill_n(otherBus_.data(), sampleCount, 0.0f);
    if (m5Configured_)
        std::fill_n(m5OtherBus_.data(), sampleCount, 0.0f);
    std::fill_n(sendBuffer_.data(), sampleCount, 0.0f);
    std::fill_n(keysSendBuffer_.data(), sampleCount, 0.0f);
    lastUnmaskReductionDb_ = 0.0f;
    for (auto &band : lastDynamicReductionDb_) {
        band.fill(0.0f);
    }
    lastUnmaskReductionDbPerBand_.fill(0.0f);
    keysStyleProcessed_ = false;
    const SignalPathTrack *keysStyle = nullptr;

    // The active reverb still receives zero blocks between clips or when sends are off.
    const auto reverbMode = effectiveReverbMode(reverbParams, styleBypass);
    const bool smartMode = reverbMode == ReverbMode::Smart;
    const bool reverbActive = reverbMode != ReverbMode::Off;
    if (reverbActive) {
        std::fill_n(sendBuffer_.data(), sampleCount, 0.0f);
    }

    bool anySolo = false;
    for (std::size_t i = 0; i < n; ++i) {
        if (tracks[i].mix.solo) {
            anySolo = true;
            break;
        }
    }

    const auto updateVocalBands = [intensity](DynamicBiquadEQ &eq, const DynamicBandConfig *bands,
                                              std::size_t count) {
        std::array<DynamicBandConfig, DynamicBiquadEQ::kMaxBands> scaledBands{};
        for (std::size_t b = 0; b < count; ++b) {
            scaledBands[b] = bands[b];
            scaledBands[b].reductionScale = intensity;
        }
        eq.updateBands(scaledBands.data(), count);
    };

    // Copy raw track data into scratch, apply DynamicBiquadEQ (vocals) and ChannelEq.
    std::array<bool, kMaxTracks> presentNow{};
    for (std::size_t i = 0; i < n; ++i) {
        const auto &t = tracks[i];
        const auto slot = stateIndex(t, i);
        if (slot >= kMaxTracks) {
            continue;
        }
        auto &state = trackStates_[slot];
        const auto owner = t.trackIndex == kUnspecifiedTrack ? kUnspecifiedTrack : t.trackId;
        if (state.owner != owner) {
            state.reset(owner);
        }
        for (auto &band : state.dynamicReductionDb) {
            band.fill(0.0f);
        }
        state.detectorChannels = 0;
        std::uint32_t ch = t.channels;
        if (ch == 0)
            ch = 2;
        if (ch > 2)
            ch = 2;

        const float *src = t.data;
        const bool audible = anySolo ? t.mix.solo : !t.mix.muted;
        const float trackGain =
            (t.mix.gain >= 0.0f && std::isfinite(t.mix.gain)) ? t.mix.gain : 0.0f;

        // Clip-summed Vocal before either insert. Use the effective mute/solo target
        // and fader gain; the audio gate ramp and pan belong to the audible mix.
        if (t.role == TrackRole::Vocal && audible && trackGain > 0.0f && src != nullptr) {
            if (ch == 1) {
                for (std::size_t f = 0; f < numFrames; ++f) {
                    const float sample = src[f] * trackGain;
                    vocalKey_[2 * f] += sample;
                    vocalKey_[2 * f + 1] += sample;
                }
            } else {
                for (std::size_t f = 0; f < sampleCount; ++f) {
                    vocalKey_[f] += src[f] * trackGain;
                }
            }
        }

        // raw -> scratch
        auto &scratch = trackScratch_[i];
        if (ch == 1) {
            for (std::size_t f = 0; f < numFrames; ++f) {
                scratch[f] = (src != nullptr) ? src[f] : 0.0f;
            }
        } else {
            for (std::size_t f = 0; f < numFrames * 2; ++f) {
                scratch[f] = (src != nullptr) ? src[f] : 0.0f;
            }
        }

        // The silence gate controls audible processing and applied reduction telemetry.
        const float trackLevelDb = blockPeakDb(scratch.data(), numFrames, ch);
        const bool aboveSilence = trackLevelDb >= silenceThresholdDb_;

        // DynamicBiquadEQ (insert, only vocals).
        if (t.role == TrackRole::Vocal && t.dynamicEqBandCount > 0) {
            const std::size_t bandCount =
                std::min(t.dynamicEqBandCount, DynamicBiquadEQ::kMaxBands);
            updateVocalBands(state.vocalEq, t.dynamicEqBands, bandCount);
            state.detectorChannels = ch;
            if (!aboveSilence) {
                // Keep the insert dry while its detector and filter histories advance.
                state.vocalEq.advance(scratch.data(), ch, numFrames);
            }
        }
        if (state.detectorChannels != 0 && aboveSilence) {
            if (ch == 1) {
                state.vocalEq.processMonoInPlace(scratch.data(), numFrames);
            } else {
                state.vocalEq.processStereoInPlace(scratch.data(), numFrames);
            }
            for (std::size_t b = 0; b < state.vocalEq.numBands(); ++b) {
                for (std::size_t channel = 0; channel < ch; ++channel) {
                    const float r = state.vocalEq.lastBandReductionDb(b, channel);
                    state.dynamicReductionDb[b][channel] = r;
                    if (r < lastDynamicReductionDb_[b][channel]) {
                        lastDynamicReductionDb_[b][channel] = r;
                    }
                }
            }
        }

        // Keep the complete M4 insert and send history for Policy C. The
        // adaptive dry copy selects a profile instead of cascading both EQs.
        const bool profileVocal = usePreparedVoice && t.role == TrackRole::Vocal;
        if (profileVocal) {
            state.profileChannels = ch;
            const auto samples = numFrames * ch;
            std::copy_n(scratch.data(), samples, m5VocalScratch_.data());
            for (std::size_t profile = 0; profile < state.voiceProfileEq.size(); ++profile) {
                auto &eq = state.voiceProfileEq[profile];
                if (eq.numBands() == 0)
                    continue;
                updateVocalBands(eq, eq.bands().data(), eq.numBands());
                if (!aboveSilence) {
                    eq.advance(src, ch, numFrames);
                    continue;
                }
                if (src)
                    std::copy_n(src, samples, profileScratch_.data());
                else
                    std::fill_n(profileScratch_.data(), samples, 0.0F);
                if (ch == 1)
                    eq.processMonoInPlace(profileScratch_.data(), numFrames);
                else
                    eq.processStereoInPlace(profileScratch_.data(), numFrames);
                for (std::size_t f = 0; f < numFrames; ++f) {
                    if (voiceEqSelection_[f] == static_cast<int>(profile))
                        std::copy_n(profileScratch_.data() + f * ch, ch,
                                    m5VocalScratch_.data() + f * ch);
                }
            }
        }

        if (t.eqActive) {
            auto &eq = state.channelEq;
            if (!state.hasEqParams || state.lastEqParams != t.eq) {
                eq.setParams(t.eq);
                state.profileChannelEq.setParams(t.eq);
                state.lastEqParams = t.eq;
                state.hasEqParams = true;
            }
            if (ch == 1) {
                eq.processMonoInPlace(scratch.data(), numFrames);
                if (profileVocal)
                    state.profileChannelEq.processMonoInPlace(m5VocalScratch_.data(), numFrames);
            } else {
                eq.processStereoInPlace(scratch.data(), numFrames);
                if (profileVocal)
                    state.profileChannelEq.processStereoInPlace(m5VocalScratch_.data(), numFrames);
            }
        }

        // Tap the post-EQ track signal for spectrum analysis (before gain/pan).
        if (tapBuffer_ != nullptr && t.sourceTrackIndex >= 0 &&
            static_cast<std::size_t>(t.sourceTrackIndex) == tapTrackIndex_) {
            if (ch == 1) {
                for (std::size_t f = 0; f < numFrames; ++f) {
                    tapBuffer_[2 * f] = scratch[f];
                    tapBuffer_[2 * f + 1] = scratch[f];
                }
            } else {
                for (std::size_t f = 0; f < numFrames * 2; ++f) {
                    tapBuffer_[f] = scratch[f];
                }
            }
            tapFrames_ = numFrames;
        }

        // Mute/solo gate, smoothed sample by sample. A track that just (re)appeared in
        // the block snaps to its target instead of fading in: a muted clip must not
        // leak its attack through a stale gate state.
        const float gateTarget = audible ? 1.0f : 0.0f;
        if (!state.wasPresent) {
            state.gateGain = gateTarget;
        }
        float gate = state.gateGain;
        if (gate != gateTarget) {
            for (std::size_t f = 0; f < numFrames; ++f) {
                gate += std::clamp(gateTarget - gate, -gateRampStep_, gateRampStep_);
                if (ch == 1) {
                    scratch[f] *= gate;
                } else {
                    scratch[2 * f] *= gate;
                    scratch[2 * f + 1] *= gate;
                }
                if (profileVocal) {
                    m5VocalScratch_[f * ch] *= gate;
                    if (ch == 2)
                        m5VocalScratch_[2 * f + 1] *= gate;
                }
            }
            state.gateGain = gate;
        } else if (gate != 1.0f) {
            const std::size_t count = (ch == 1) ? numFrames : numFrames * 2;
            for (std::size_t f = 0; f < count; ++f) {
                scratch[f] *= gate;
                if (profileVocal)
                    m5VocalScratch_[f] *= gate;
            }
        }
        presentNow[slot] = true;

        // The preset is shared across Keys tracks. Use the first configured
        // snapshot for the entire bus, even if that track currently has no audio.
        if (t.role == TrackRole::Keys && keysStyle == nullptr &&
            (t.staticCarveBandCount > 0 || t.unmaskBandCount > 0)) {
            keysStyle = &t;
        }

        if (trackGain == 0.0f) {
            continue;
        }
        const auto pan = computePanGains(t.mix.pan);
        const float leftGain = trackGain * pan.left;
        const float rightGain = trackGain * pan.right;
        const std::size_t rightOffset = ch - 1;
        auto &bus = t.role == TrackRole::Vocal  ? vocalBus_
                    : t.role == TrackRole::Keys ? keysBus_
                                                : otherBus_;
        // Keep the M4 summation intact even when an M5 dependency fails mid-block.
        auto *m5Bus = &m5OtherBus_;
        if (t.role == TrackRole::Bass ||
            (t.role == TrackRole::Keys && t.m5KeysRole == M5KeysRole::Bass)) {
            m5Bus = &keysBassBus_;
        } else if (t.role == TrackRole::Keys) {
            m5Bus = &keysRiffBus_;
        }
        for (std::size_t f = 0; f < numFrames; ++f) {
            const float left = scratch[f * ch];
            const float right = scratch[f * ch + rightOffset];
            bus[2 * f] += (std::isfinite(left) ? left : 0.0f) * leftGain;
            bus[2 * f + 1] += (std::isfinite(right) ? right : 0.0f) * rightGain;
            if (profileVocal) {
                const float profileLeft = m5VocalScratch_[f * ch];
                const float profileRight = m5VocalScratch_[f * ch + rightOffset];
                m5VocalBus_[2 * f] += (std::isfinite(profileLeft) ? profileLeft : 0.0F) * leftGain;
                m5VocalBus_[2 * f + 1] +=
                    (std::isfinite(profileRight) ? profileRight : 0.0F) * rightGain;
            }
            if (m5Configured_ && t.role != TrackRole::Vocal) {
                (*m5Bus)[2 * f] += (std::isfinite(left) ? left : 0.0f) * leftGain;
                (*m5Bus)[2 * f + 1] += (std::isfinite(right) ? right : 0.0f) * rightGain;
            }
        }

        // Rev is a per-track post-fader tap, before processing the dry Keys bus.
        const float send = std::clamp(t.reverbSend, 0.0f, 1.0f);
        if (reverbActive && send > 0.0f) {
            const float sendLeft = trackGain * send * pan.left;
            const float sendRight = trackGain * send * pan.right;
            for (std::size_t f = 0; f < numFrames; ++f) {
                sendBuffer_[2 * f] += scratch[f * ch] * sendLeft;
                sendBuffer_[2 * f + 1] += scratch[f * ch + rightOffset] * sendRight;
                if (t.role == TrackRole::Keys) {
                    keysSendBuffer_[2 * f] += scratch[f * ch] * sendLeft;
                    keysSendBuffer_[2 * f + 1] += scratch[f * ch + rightOffset] * sendRight;
                }
            }
        }
    }
    for (std::size_t slot = 0; slot < trackStates_.size(); ++slot) {
        auto &state = trackStates_[slot];
        state.wasPresent = presentNow[slot];
        if (!state.wasPresent && state.detectorChannels != 0) {
            // Live omits tracks between clips. Advance the last known insert on
            // silence; ownership is still checked when a track claims this slot.
            auto &eq = state.vocalEq;
            updateVocalBands(eq, eq.bands().data(), eq.numBands());
            eq.advance(nullptr, state.detectorChannels, numFrames);
        }
        if (usePreparedVoice && !state.wasPresent && state.profileChannels != 0) {
            for (auto &eq : state.voiceProfileEq) {
                updateVocalBands(eq, eq.bands().data(), eq.numBands());
                eq.advance(nullptr, state.profileChannels, numFrames);
            }
        }
    }

    if (keysStyle != nullptr) {
        const auto &t = *keysStyle;
        // Configure bands on a stack-only scaled snapshot; no allocation in the callback.
        const std::size_t staticCount =
            std::min(t.staticCarveBandCount, SidechainUnmasker::kMaxBands);
        const std::size_t sideCount = std::min(t.unmaskBandCount, SidechainUnmasker::kMaxBands);
        std::array<StaticCarveBand, SidechainUnmasker::kMaxBands> scaledStatic{};
        std::array<SidechainBandConfig, SidechainUnmasker::kMaxBands> scaledSide{};
        for (std::size_t b = 0; b < staticCount; ++b) {
            scaledStatic[b] = t.staticCarveBands[b];
            scaledStatic[b].gainDb *= intensity;
        }
        for (std::size_t b = 0; b < sideCount; ++b) {
            scaledSide[b] = t.unmaskBands[b];
            scaledSide[b].reductionScale = intensity;
        }
        if (t.unmaskMode == UnmaskingMode::StaticCarve && staticCount > 0) {
            unmasker_.setMode(UnmaskingMode::StaticCarve);
            unmasker_.updateStaticBands(scaledStatic.data(), staticCount);
        } else if (t.unmaskMode == UnmaskingMode::SidechainDynamic && sideCount > 0) {
            unmasker_.setMode(UnmaskingMode::SidechainDynamic);
            unmasker_.updateSidechainBands(scaledSide.data(), sideCount);
        } else if (sideCount > 0) {
            unmasker_.setMode(UnmaskingMode::SidechainDynamic);
            unmasker_.updateSidechainBands(scaledSide.data(), sideCount);
        } else if (staticCount > 0) {
            unmasker_.setMode(UnmaskingMode::StaticCarve);
            unmasker_.updateStaticBands(scaledStatic.data(), staticCount);
        } else {
            unmasker_.setMode(UnmaskingMode::Off);
        }

        if (unmasker_.mode() != UnmaskingMode::Off) {
            const bool aboveSilence =
                blockPeakDb(keysBus_.data(), numFrames, 2) >= silenceThresholdDb_;
            float *target = keysBus_.data();
            if (!aboveSilence) {
                // Advance the DSP clock even on quiet blocks. Keep the quiet bus dry
                // and its reduction meters at zero; the output is overwritten below.
                std::copy_n(target, sampleCount, outStereo);
                target = outStereo;
            }
            // With no audible Vocal the same key is zero, allowing normal release.
            unmasker_.processStereoInPlace(vocalKey_.data(), target, numFrames);
            keysStyleProcessed_ = true;
            if (aboveSilence && unmasker_.mode() == UnmaskingMode::SidechainDynamic) {
                for (std::size_t b = 0; b < sideCount; ++b) {
                    const float reduction = unmasker_.lastBandAppliedGainDb(b);
                    lastUnmaskReductionDbPerBand_[b] = reduction;
                    lastUnmaskReductionDb_ = std::min(lastUnmaskReductionDb_, reduction);
                }
            } else if (aboveSilence && unmasker_.mode() == UnmaskingMode::StaticCarve) {
                for (std::size_t b = 0; b < staticCount; ++b) {
                    lastUnmaskReductionDbPerBand_[b] = unmasker_.lastBandAppliedGainDb(b);
                }
            }
        }
    }

    const float dryMasterGain = masterGain >= 0.0f && std::isfinite(masterGain) ? masterGain : 1.0f;
    const float styleWetTarget = std::clamp(styleTarget, 0.0f, 1.0f);

    // M5 is a coherent opt-in replacement for the adaptive dry graph. If any
    // prepared dependency is unavailable, the original M4 buses below remain
    // authoritative and no partial adaptive contribution is mixed.
    if (m5Configured_ && !m5FallbackLatched_ && m5Path_ != nullptr) {
        const auto &vocal = usePreparedVoice ? m5VocalBus_ : vocalBus_;
        m5Status_ = m5Path_->processInterleaved(
            keysBassBus_.data(), keysRiffBus_.data(), vocal.data(), vocalKey_.data(),
            m5OtherBus_.data(), m5WetBuffer_.data(), outStereo, numFrames, usePreparedVoice);
        if (m5Status_ == m5::M5PathStatus::Ready) {
            // M5 has produced the aligned musical sum and its harmonic/tail return.
            // Keep Vocal/Other sends and any Keys sends not owned by KeysTail.
            for (std::size_t i = 0; i < sampleCount; ++i)
                outStereo[i] *= dryMasterGain;
            if (reverbActive) {
                if (m5Path_->keysTailEnabled()) {
                    for (std::size_t i = 0; i < sampleCount; ++i)
                        sendBuffer_[i] -= keysSendBuffer_[i];
                }
                if (smartMode) {
                    smartReverb_.setParams(reverbParams);
                    smartReverb_.processWetStereoInPlace(vocalKey_.data(), sendBuffer_.data(),
                                                         numFrames);
                } else {
                    stereoReverb_.setParams(stereoReverbParams(reverbParams));
                    stereoReverb_.processWetStereoInPlace(sendBuffer_.data(), numFrames);
                }
                if (smartMode) {
                    float gain = reverbStyleGain_;
                    const float coeff = reverbRampCoeff_;
                    for (std::size_t i = 0; i < sampleCount; i += 2) {
                        gain += (styleWetTarget - gain) * coeff;
                        sendBuffer_[i] *= gain;
                        sendBuffer_[i + 1] *= gain;
                    }
                    reverbStyleGain_ = gain;
                }
            }
            m5Path_->alignReverbReturn(sendBuffer_.data(), numFrames);
            if (reverbActive) {
                for (std::size_t i = 0; i < sampleCount; ++i)
                    outStereo[i] += sendBuffer_[i] * masterGain;
            }
            m5Path_->processGlueInterleaved(outStereo, numFrames);
            limiter_.setParams(limiterParams);
            if (limiterParams.enabled)
                limiter_.processStereoInPlace(outStereo, numFrames);
            lastMasterGainReductionDb_ = limiter_.lastGainReductionDb();
            return;
        }
        // The block shape and coordinate were validated before touching the
        // graph. Invalid here, like Missing/Stale/Unavailable, is a resource failure.
        m5FallbackLatched_ = m5Status_ != m5::M5PathStatus::Disabled;
        // The M4 fallback still owns the unified Keys bus. The split buses are
        // only an adaptive input and must not make a failed bundle partial.
    }
    for (std::size_t i = 0; i < sampleCount; ++i) {
        outStereo[i] = (vocalBus_[i] + keysBus_[i] + otherBus_[i]) * dryMasterGain;
    }

    // SmartReverb smooths its wet gain per frame; avoid cascading it with the
    // block-rate style smoothing used by the other modules.
    if (reverbActive) {
        if (smartMode) {
            smartReverb_.setParams(reverbParams);
            smartReverb_.processWetStereoInPlace(vocalKey_.data(), sendBuffer_.data(), numFrames);
        } else {
            stereoReverb_.setParams(stereoReverbParams(reverbParams));
            stereoReverb_.processWetStereoInPlace(sendBuffer_.data(), numFrames);
        }

        if (smartMode) {
            // Smooth changes in style wet gain while SmartReverb owns the bus.
            float gain = reverbStyleGain_;
            const float coeff = reverbRampCoeff_;
            for (std::size_t i = 0; i < sampleCount; i += 2) {
                gain += (styleWetTarget - gain) * coeff;
                outStereo[i] += sendBuffer_[i] * masterGain * gain;
                outStereo[i + 1] += sendBuffer_[i + 1] * masterGain * gain;
            }
            reverbStyleGain_ = gain;
        } else {
            for (std::size_t i = 0; i < sampleCount; ++i) {
                outStereo[i] += sendBuffer_[i] * masterGain;
            }
        }
    }
    if (reverbParams.enabled && !smartMode) {
        // Keep the SmartReverb ramp current even while its return is disconnected.
        const double frames = static_cast<double>(numFrames);
        const double decay =
            std::exp(-frames / (0.010 * (sampleRate_ > 0.0 ? sampleRate_ : 48000.0)));
        reverbStyleGain_ =
            styleWetTarget + (reverbStyleGain_ - styleWetTarget) * static_cast<float>(decay);
    }

    // Limiter.
    limiter_.setParams(limiterParams);
    if (limiterParams.enabled) {
        limiter_.processStereoInPlace(outStereo, numFrames);
    }
    lastMasterGainReductionDb_ = limiter_.lastGainReductionDb();
}

} // namespace dsp
float dsp::SignalPath::lastDynamicBandReductionDb(std::size_t band) const noexcept {
    return lastDynamicBandReductionDb(band, 0);
}

float dsp::SignalPath::lastDynamicBandReductionDb(std::size_t band,
                                                  std::size_t channel) const noexcept {
    if (band >= DynamicBiquadEQ::kMaxBands || channel >= 2) {
        return 0.0f;
    }
    return lastDynamicReductionDb_[band][channel];
}

float dsp::SignalPath::lastDynamicBandReductionDb(std::size_t trackIndex, std::size_t trackId,
                                                  std::size_t band,
                                                  std::size_t channel) const noexcept {
    if (trackIndex >= kMaxTracks || band >= DynamicBiquadEQ::kMaxBands || channel >= 2) {
        return 0.0f;
    }
    const auto &state = trackStates_[trackIndex];
    if (state.owner != trackId) {
        return 0.0f;
    }
    return state.dynamicReductionDb[band][channel];
}

float dsp::SignalPath::lastUnmaskBandReductionDb(std::size_t band) const noexcept {
    if (band >= SidechainUnmasker::kMaxBands) {
        return 0.0f;
    }
    return lastUnmaskReductionDbPerBand_[band];
}

dsp::ReductionFrame dsp::SignalPath::trackReductionFrame(std::size_t trackIndex,
                                                         std::uint64_t trackId) const noexcept {
    ReductionFrame frame{};
    frame.trackIndex = trackIndex;
    frame.trackId = trackId;
    frame.valid = false;
    if (trackIndex >= trackStates_.size()) {
        return frame;
    }
    const auto &state = trackStates_[trackIndex];
    if (!state.wasPresent || state.owner != trackId) {
        return frame;
    }
    frame.valid = true;
    for (std::size_t channel = 0; channel < state.detectorChannels; ++channel) {
        for (std::size_t band = 0; band < DynamicBiquadEQ::kMaxBands; ++band) {
            const auto index = channel * DynamicBiquadEQ::kMaxBands + band;
            const float level = state.vocalEq.lastBandDetectorDb(band, channel);
            frame.dynamicDetector[index] = level;
            if (std::isfinite(level)) {
                frame.dynamic[index] = state.dynamicReductionDb[band][channel];
            }
        }
    }
    return frame;
}

dsp::ReductionFrame dsp::SignalPath::keysReductionFrame() const noexcept {
    ReductionFrame frame{};
    frame.trackIndex = ReductionPublication::kKeysBusSlot;
    frame.valid = keysStyleProcessed_;
    if (frame.valid) {
        frame.unmask = lastUnmaskReductionDbPerBand_;
        for (std::size_t band = 0; band < SidechainUnmasker::kMaxBands; ++band) {
            frame.unmaskDetector[band] = unmasker_.lastBandDetectorDb(band);
        }
    }
    return frame;
}
