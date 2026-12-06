#include "dsp/SignalPath.h"

#include "dsp/BiquadFilter.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

namespace dsp {

namespace {

constexpr float kPi = 3.14159265358979323846f;

struct SendPanGains {
    float left;
    float right;
};

inline SendPanGains computeSendPanGains(float pan) noexcept {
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
    sampleRate_ = sampleRate;
    mixer_.setMasterGain(1.0f);
    limiter_.prepare(sampleRate);
    smartReverb_.prepare(sampleRate);
    stereoReverb_.prepare(sampleRate);
    unmasker_.prepare(sampleRate);

    for (auto &eq : vocalEq_) {
        eq.setSampleRate(sampleRate);
        eq.prepare(kMaxFrames);
    }

    for (auto &eq : channelEq_) {
        eq.prepare(sampleRate);
    }
    channelEqHasParams_.fill(false);

    for (auto &buf : trackScratch_) {
        buf.assign(2 * kMaxFrames, 0.0f);
    }
    sendBuffer_.assign(2 * kMaxFrames, 0.0f);
    vocalKey_.assign(2 * kMaxFrames, 0.0f);

    // 10 ms linear gate: long enough to hide a solo/mute step, short enough to feel
    // immediate. The step is per sample and is recomputed only on prepare().
    const double safeRate = sampleRate > 0.0 ? sampleRate : 48000.0;
    gateRampStep_ = static_cast<float>(1.0 / (0.010 * safeRate));
    trackGateGain_.fill(1.0f);
    trackGatePresent_.fill(false);
    gatePrimed_ = false;

    // One-pole coefficient for the per-sample SmartReverb wet ramp (10 ms).
    reverbRampCoeff_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.010 * safeRate)));
    reverbStyleGain_ = 1.0f;
    styleAmount_ = 1.0f;
    styleAmountPrimed_ = false;

    prepared_ = true;
}

void SignalPath::setSilenceThresholdDb(float db) noexcept {
    if (!std::isfinite(db)) {
        db = -50.0f;
    }
    silenceThresholdDb_ = std::clamp(db, -120.0f, 0.0f);
}

void SignalPath::reset() noexcept {
    limiter_.reset();
    smartReverb_.reset();
    stereoReverb_.reset();
    unmasker_.reset();
    for (auto &eq : vocalEq_) {
        eq.reset();
    }
    for (auto &eq : channelEq_) {
        eq.reset();
    }
    channelEqHasParams_.fill(false);
    // The next block snaps the gates to their targets instead of fading from stale
    // state left by the previous transport run.
    trackGateGain_.fill(1.0f);
    trackGatePresent_.fill(false);
    gatePrimed_ = false;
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
    if (!prepared_) {
        prepare(sampleRate_);
    }
    if (numFrames > kMaxFrames) {
        numFrames = kMaxFrames;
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

    std::fill(vocalKey_.begin(), vocalKey_.begin() + 2 * numFrames, 0.0f);
    lastUnmaskReductionDb_ = 0.0f;
    lastDynamicReductionDb_.fill(0.0f);
    lastUnmaskReductionDbPerBand_.fill(0.0f);
    bool hasVocal = false;

    bool anySolo = false;
    for (std::size_t i = 0; i < n; ++i) {
        if (tracks[i].mix.solo) {
            anySolo = true;
            break;
        }
    }

    // Copy raw track data into scratch, apply DynamicBiquadEQ (vocals) and ChannelEq.
    std::array<bool, kMaxTracks> presentNow{};
    for (std::size_t i = 0; i < n; ++i) {
        const auto &t = tracks[i];
        std::uint32_t ch = t.channels;
        if (ch == 0)
            ch = 2;
        if (ch > 2)
            ch = 2;

        const float *src = t.data;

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

        // Spec 014: the silence gate is decided once per block from the track level,
        // and the same decision drives both processing and the published reductions.
        const float trackLevelDb = blockPeakDb(scratch.data(), numFrames, ch);
        const bool aboveSilence = trackLevelDb >= silenceThresholdDb_;

        // DynamicBiquadEQ (insert, only vocals).
        if (t.role == TrackRole::Vocal && t.dynamicEqBandCount > 0 && intensity > 0.0f &&
            aboveSilence) {
            const std::size_t bandCount =
                std::min(t.dynamicEqBandCount, DynamicBiquadEQ::kMaxBands);
            std::array<DynamicBandConfig, DynamicBiquadEQ::kMaxBands> scaledBands{};
            for (std::size_t b = 0; b < bandCount; ++b) {
                scaledBands[b] = t.dynamicEqBands[b];
                scaledBands[b].depthDb *= intensity;
            }
            vocalEq_[i].updateBands(scaledBands.data(), bandCount);
            if (ch == 1) {
                vocalEq_[i].processMonoInPlace(scratch.data(), numFrames);
            } else {
                vocalEq_[i].processStereoInPlace(scratch.data(), numFrames);
            }
            for (std::size_t b = 0; b < bandCount; ++b) {
                const float r = vocalEq_[i].lastBandReductionDb(b);
                if (r < lastDynamicReductionDb_[b]) {
                    lastDynamicReductionDb_[b] = r;
                }
            }
        }

        // ChannelEq: state persists across blocks, bound to a stable track index.
        std::size_t eqTrackIndex = t.trackIndex;
        if (eqTrackIndex == static_cast<std::size_t>(-1))
            eqTrackIndex = t.trackId;
        if (eqTrackIndex == static_cast<std::size_t>(-1))
            eqTrackIndex = t.trackSlot;
        if (eqTrackIndex == static_cast<std::size_t>(-1))
            eqTrackIndex = t.stableTrackIndex;
        if (eqTrackIndex == static_cast<std::size_t>(-1))
            eqTrackIndex = t.id;
        if (eqTrackIndex == static_cast<std::size_t>(-1))
            eqTrackIndex = i;
        if (eqTrackIndex < kMaxTracks && t.eqActive) {
            auto &eq = channelEq_[eqTrackIndex];
            if (!channelEqHasParams_[eqTrackIndex] || channelEqLastParams_[eqTrackIndex] != t.eq) {
                eq.setParams(t.eq);
                channelEqLastParams_[eqTrackIndex] = t.eq;
                channelEqHasParams_[eqTrackIndex] = true;
            }
            if (ch == 1) {
                eq.processMonoInPlace(scratch.data(), numFrames);
            } else {
                eq.processStereoInPlace(scratch.data(), numFrames);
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
        const bool audible = anySolo ? t.mix.solo : !t.mix.muted;
        const float gateTarget = audible ? 1.0f : 0.0f;
        if (!gatePrimed_ || !trackGatePresent_[i]) {
            trackGateGain_[i] = gateTarget;
        }
        float gate = trackGateGain_[i];
        if (gate != gateTarget) {
            for (std::size_t f = 0; f < numFrames; ++f) {
                gate += std::clamp(gateTarget - gate, -gateRampStep_, gateRampStep_);
                if (ch == 1) {
                    scratch[f] *= gate;
                } else {
                    scratch[2 * f] *= gate;
                    scratch[2 * f + 1] *= gate;
                }
            }
            trackGateGain_[i] = gate;
        } else if (gate != 1.0f) {
            const std::size_t count = (ch == 1) ? numFrames : numFrames * 2;
            for (std::size_t f = 0; f < count; ++f) {
                scratch[f] *= gate;
            }
        }
        presentNow[i] = true;

        views_[i].data = scratch.data();
        views_[i].channels = ch;
        views_[i].numFrames = numFrames;

        // The gate above already applied mute/solo; keep Mixer from hard-gating it again.
        mixParams_[i] = t.mix;
        mixParams_[i].muted = false;
        mixParams_[i].solo = false;

        // dry tap vocal (before dynamic eq / channel eq): raw src.
        if (t.role == TrackRole::Vocal && src != nullptr) {
            hasVocal = true;
            if (ch == 1) {
                for (std::size_t f = 0; f < numFrames; ++f) {
                    const float s = src[f];
                    vocalKey_[2 * f] += s;
                    vocalKey_[2 * f + 1] += s;
                }
            } else {
                for (std::size_t f = 0; f < numFrames * 2; ++f) {
                    vocalKey_[f] += src[f];
                }
            }
        }
    }
    trackGatePresent_ = presentNow;
    gatePrimed_ = true;

    // Unmasking: target keys (and synth for compat).
    float unmaskReduction = 0.0f;
    for (std::size_t i = 0; i < n; ++i) {
        const auto &t = tracks[i];
        if (t.role != TrackRole::Keys && t.role != TrackRole::Synth) {
            continue;
        }

        // Configure bands on a stack-only scaled snapshot; no allocation in the callback.
        const std::size_t staticCount =
            std::min(t.staticCarveBandCount, SidechainUnmasker::kMaxBands);
        const std::size_t sideCount = std::min(t.unmaskBandCount, SidechainUnmasker::kMaxBands);
        std::array<StaticCarveBand, SidechainUnmasker::kMaxBands> scaledStatic{};
        std::array<SidechainBandConfig, SidechainUnmasker::kMaxBands> scaledSide{};
        if (intensity > 0.0f) {
            for (std::size_t b = 0; b < staticCount; ++b) {
                scaledStatic[b] = t.staticCarveBands[b];
                scaledStatic[b].gainDb *= intensity;
            }
            for (std::size_t b = 0; b < sideCount; ++b) {
                scaledSide[b] = t.unmaskBands[b];
                scaledSide[b].maxReductionDb *= intensity;
            }
        }
        if (intensity <= 0.0f) {
            unmasker_.setMode(UnmaskingMode::Off);
        } else if (t.unmaskMode == UnmaskingMode::StaticCarve && staticCount > 0) {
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

        if (unmasker_.mode() == UnmaskingMode::Off) {
            continue;
        }

        std::uint32_t ch = views_[i].channels;
        if (ch == 0)
            ch = 2;
        if (ch > 2)
            ch = 2;

        // The target track is below the silence threshold: leave it untouched and keep
        // the published reductions at zero instead of showing a curve driven by noise.
        if (blockPeakDb(trackScratch_[i].data(), numFrames, ch) < silenceThresholdDb_) {
            continue;
        }

        const float *keyPtr = hasVocal ? vocalKey_.data() : nullptr;
        if (ch == 1) {
            unmasker_.processMonoInPlace(keyPtr, trackScratch_[i].data(), numFrames);
        } else {
            unmasker_.processStereoInPlace(keyPtr, trackScratch_[i].data(), numFrames);
        }

        if (unmasker_.mode() == UnmaskingMode::SidechainDynamic && t.unmaskBandCount > 0) {
            for (std::size_t b = 0; b < t.unmaskBandCount && b < SidechainUnmasker::kMaxBands;
                 ++b) {
                const float r = unmasker_.lastBandReductionDb(b);
                if (r < lastUnmaskReductionDbPerBand_[b]) {
                    lastUnmaskReductionDbPerBand_[b] = r;
                }
                if (r < unmaskReduction) {
                    unmaskReduction = r;
                }
            }
        } else if (t.unmaskBandCount > 0 && t.unmaskBandCount <= SidechainUnmasker::kMaxBands) {
            float r = unmasker_.lastBandReductionDb(0);
            if (r < unmaskReduction) {
                unmaskReduction = r;
            }
        }
    }
    lastUnmaskReductionDb_ = unmaskReduction;

    // Reverb mode. The SmartReverb belongs to the style preset; the plain stereo
    // reverb is the master FX of Spec 009 and stays audible when the style is
    // bypassed. Only the style bus follows the style amount.
    const bool smartMode = reverbParams.enabled;
    const bool stereoMode = (!smartMode) && reverbParams.reverb.enabled;
    const bool reverbActive = smartMode || stereoMode;
    // The wet target follows the smoothed style amount, so the A/B switch and the
    // intensity slider fade the style reverb instead of stepping it.
    const float styleWetTarget = std::clamp(intensity, 0.0f, 1.0f);

    std::fill(sendBuffer_.begin(), sendBuffer_.begin() + 2 * numFrames, 0.0f);
    bool anySend = false;
    for (std::size_t i = 0; i < n; ++i) {
        if (tracks[i].reverbSend > 0.0f) {
            anySend = true;
            break;
        }
    }
    const bool reverbBusActive = reverbActive && anySend;

    if (reverbBusActive) {
        if (smartMode) {
            smartReverb_.setParams(reverbParams);
        } else {
            stereoReverb_.setParams(reverbParams.reverb);
        }

        for (std::size_t i = 0; i < n; ++i) {
            const auto &t = tracks[i];
            const auto &v = views_[i];
            if (v.data == nullptr)
                continue;
            const float trackGain =
                (t.mix.gain >= 0.0f && std::isfinite(t.mix.gain)) ? t.mix.gain : 0.0f;
            const float send = std::clamp(t.reverbSend, 0.0f, 1.0f);
            if (trackGain == 0.0f || send == 0.0f)
                continue;
            const auto gains = computeSendPanGains(t.mix.pan);
            const float gl = trackGain * send * gains.left;
            const float gr = trackGain * send * gains.right;
            if (v.channels == 1) {
                for (std::size_t f = 0; f < numFrames; ++f) {
                    const float s = v.data[f];
                    sendBuffer_[2 * f] += s * gl;
                    sendBuffer_[2 * f + 1] += s * gr;
                }
            } else {
                for (std::size_t f = 0; f < numFrames; ++f) {
                    sendBuffer_[2 * f] += v.data[2 * f] * gl;
                    sendBuffer_[2 * f + 1] += v.data[2 * f + 1] * gr;
                }
            }
        }

        if (smartMode) {
            smartReverb_.processWetStereoInPlace(vocalKey_.data(), sendBuffer_.data(), numFrames);
        } else {
            stereoReverb_.processWetStereoInPlace(sendBuffer_.data(), numFrames);
        }
    }

    // Mixer.
    mixer_.setMasterGain(masterGain);
    // views/mixParams as spans of size n
    mixer_.mixBlock(std::span<const TrackBufferView>(views_.data(), n),
                    std::span<const TrackMixParams>(mixParams_.data(), n), outStereo, numFrames);

    // Reverb return.
    if (reverbBusActive) {
        if (smartMode) {
            // The style wet fades with a one-pole (10 ms) so the A/B switch and the
            // intensity slider never step the reverb return.
            float gain = reverbStyleGain_;
            const float coeff = reverbRampCoeff_;
            for (std::size_t i = 0; i < 2 * numFrames; ++i) {
                gain += (styleWetTarget - gain) * coeff;
                outStereo[i] += sendBuffer_[i] * masterGain * gain;
            }
            reverbStyleGain_ = gain;
        } else {
            for (std::size_t i = 0; i < 2 * numFrames; ++i) {
                outStereo[i] += sendBuffer_[i] * masterGain;
            }
        }
    } else if (smartMode) {
        // No send this block: keep the ramp state current so the next wet block does
        // not start from a stale level.
        const double frames = static_cast<double>(2 * numFrames);
        const double decay =
            std::exp(-frames / (0.010 * (sampleRate_ > 0.0 ? sampleRate_ : 48000.0)));
        reverbStyleGain_ =
            styleWetTarget + (reverbStyleGain_ - styleWetTarget) * static_cast<float>(decay);
        if (std::abs(styleWetTarget - reverbStyleGain_) < 1.0e-4f) {
            reverbStyleGain_ = styleWetTarget;
        }
    }

    // Limiter.
    limiter_.prepare(sampleRate_);
    limiter_.setParams(limiterParams);
    if (limiterParams.enabled) {
        limiter_.processStereoInPlace(outStereo, numFrames);
    }
    lastMasterGainReductionDb_ = limiter_.lastGainReductionDb();
}

} // namespace dsp
float dsp::SignalPath::lastDynamicBandReductionDb(std::size_t band) const noexcept {
    if (band >= DynamicBiquadEQ::kMaxBands) {
        return 0.0f;
    }
    return lastDynamicReductionDb_[band];
}

float dsp::SignalPath::lastUnmaskBandReductionDb(std::size_t band) const noexcept {
    if (band >= SidechainUnmasker::kMaxBands) {
        return 0.0f;
    }
    return lastUnmaskReductionDbPerBand_[band];
}
