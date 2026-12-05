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

} // namespace

void SignalPath::prepare(double sampleRate) {
    sampleRate_ = sampleRate;
    mixer_.setMasterGain(1.0f);
    limiter_.prepare(sampleRate);
    reverb_.prepare(sampleRate);
    unmasker_.prepare(sampleRate);

    const std::size_t maxFrames = 4096;
    sendBuffer_.assign(2 * maxFrames, 0.0f);
    trackEqScratch_.assign(kMaxTracks * maxFrames * 2, 0.0f);
    prepared_ = true;
}

void SignalPath::reset() noexcept {
    limiter_.reset();
    reverb_.reset();
    unmasker_.reset();
}

void SignalPath::process(std::span<const SignalPathTrack> tracks, float *outStereo,
                         std::size_t numFrames, float masterGain,
                         const MasterLimiterParams &limiterParams,
                         const SmartReverbParams &reverbParams) noexcept {
    if (outStereo == nullptr || numFrames == 0) {
        return;
    }
    if (!prepared_) {
        prepare(sampleRate_);
    }

    const std::size_t nTracks = tracks.size();
    std::vector<TrackBufferView> views;
    views.resize(nTracks);

    // Vocal key buffer (sum of vocal tracks) for unmasking.
    std::vector<float> vocalKey(2 * numFrames, 0.0f);
    bool hasVocal = false;

    // Apply EQ into scratch buffers and build views.
    for (std::size_t i = 0; i < nTracks; ++i) {
        const auto &t = tracks[i];
        const float *src = t.data;
        float *dst = nullptr;
        std::uint32_t ch = t.channels;
        if (ch == 0)
            ch = 2;
        if (ch > 2)
            ch = 2;

        if (t.eqActive) {
            dst = trackEqScratch_.data() + i * 4096 * 2; // assumes numFrames <= 4096
            // copy
            if (ch == 1) {
                for (std::size_t f = 0; f < numFrames; ++f) {
                    dst[f] = (src != nullptr) ? src[f] : 0.0f;
                }
            } else {
                for (std::size_t f = 0; f < numFrames * 2; ++f) {
                    dst[f] = (src != nullptr) ? src[f] : 0.0f;
                }
            }
            // EQ
            ChannelEq eq;
            eq.prepare(sampleRate_);
            eq.setParams(t.eq);
            if (ch == 1) {
                eq.processMonoInPlace(dst, numFrames);
            } else {
                eq.processStereoInPlace(dst, numFrames);
            }
        } else {
            dst = const_cast<float *>(src);
        }

        views[i].data = dst;
        views[i].channels = ch;
        views[i].numFrames = numFrames;

        // accumulate vocal key
        if (t.role == TrackRole::Vocal && dst != nullptr) {
            hasVocal = true;
            if (ch == 1) {
                for (std::size_t f = 0; f < numFrames; ++f) {
                    const float s = dst[f];
                    vocalKey[2 * f] += s;
                    vocalKey[2 * f + 1] += s;
                }
            } else {
                for (std::size_t f = 0; f < numFrames * 2; ++f) {
                    vocalKey[f] += dst[f];
                }
            }
        }
    }

    // Unmasking: for synth tracks, apply sidechain unmasker with vocal key.
    // We need mutable synth buffers. If eq inactive, dst points to const input; can't modify.
    // To be safe, copy synth track buffers to scratch when unmasking needed.
    // Simplified: apply unmasking only when track has bands and we can use a scratch.
    float unmaskReduction = 0.0f;
    for (std::size_t i = 0; i < nTracks; ++i) {
        const auto &t = tracks[i];
        if (t.role != TrackRole::Synth)
            continue;
        if (t.unmaskBandCount == 0)
            continue;
        if (views[i].data == nullptr)
            continue;

        // ensure mutable buffer
        float *synthBuf = trackEqScratch_.data() + i * 4096 * 2;
        // copy current view into synthBuf
        if (views[i].channels == 1) {
            for (std::size_t f = 0; f < numFrames; ++f)
                synthBuf[f] = views[i].data[f];
        } else {
            for (std::size_t f = 0; f < numFrames * 2; ++f)
                synthBuf[f] = views[i].data[f];
        }

        unmasker_.setSidechainBands(t.unmaskBands, t.unmaskBandCount);
        const float *keyPtr = hasVocal ? vocalKey.data() : nullptr;
        if (keyPtr != nullptr) {
            // processStereoInPlace expects stereo key; if vocal key is stereo, ok.
            unmasker_.processStereoInPlace(keyPtr, synthBuf, numFrames);
        }
        views[i].data = synthBuf;
        // track reduction
        if (t.unmaskBandCount > 0) {
            unmaskReduction = std::min(unmaskReduction, unmasker_.lastBandReductionDb(0));
        }
    }
    lastUnmaskReductionDb_ = unmaskReduction;

    // Reverb send bus.
    std::fill(sendBuffer_.begin(), sendBuffer_.begin() + 2 * numFrames, 0.0f);
    bool reverbActive = reverbParams.enabled;
    bool anySend = false;
    for (std::size_t i = 0; i < nTracks; ++i) {
        if (tracks[i].reverbSend > 0.0f) {
            anySend = true;
            break;
        }
    }
    reverbActive = reverbActive && anySend;

    // mute/solo
    bool anySolo = false;
    for (std::size_t i = 0; i < nTracks; ++i) {
        if (tracks[i].mix.solo) {
            anySolo = true;
            break;
        }
    }

    if (reverbActive) {
        reverb_.setParams(reverbParams);
        for (std::size_t i = 0; i < nTracks; ++i) {
            const auto &t = tracks[i];
            const auto &v = views[i];
            if (v.data == nullptr)
                continue;
            const bool active = anySolo ? t.mix.solo : !t.mix.muted;
            if (!active)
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
        reverb_.processWetStereoInPlace(vocalKey.data(), sendBuffer_.data(), numFrames);
    }

    std::vector<TrackMixParams> mixParams;
    mixParams.reserve(nTracks);
    for (std::size_t i = 0; i < nTracks; ++i) {
        mixParams.push_back(tracks[i].mix);
    }

    mixer_.setMasterGain(masterGain);
    mixer_.mixBlock(views, mixParams, outStereo, numFrames);
    // Need mixParams vector
    // redo properly:
    // (above call invalid) -> we'll restructure below
    // Apply reverb wet return
    if (reverbActive) {
        for (std::size_t i = 0; i < 2 * numFrames; ++i) {
            outStereo[i] += sendBuffer_[i] * masterGain;
        }
    }

    // Limiter
    limiter_.prepare(sampleRate_);
    limiter_.setParams(limiterParams);
    if (limiterParams.enabled) {
        limiter_.processStereoInPlace(outStereo, numFrames);
    }
    lastMasterGainReductionDb_ = limiter_.lastGainReductionDb();
}

} // namespace dsp