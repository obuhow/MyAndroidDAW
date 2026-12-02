#include "dsp/Mixer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace dsp {

namespace {

constexpr float kPi = 3.14159265358979323846f;

inline std::pair<float, float> computePanGains(float pan) noexcept {
    pan = std::clamp(pan, -1.0f, 1.0f);
    const float theta = (pan + 1.0f) * kPi / 4.0f;
    const float leftGain = std::cos(theta);
    const float rightGain = std::sin(theta);
    return {leftGain, rightGain};
}

inline bool isFinite(float value) noexcept {
    return std::isfinite(value);
}

inline float sanitize(float value) noexcept {
    return isFinite(value) ? value : 0.0f;
}

}  // namespace

void Mixer::setMasterGain(float gain) noexcept {
    masterGain_ = (gain >= 0.0f && isFinite(gain)) ? gain : 1.0f;
}

void Mixer::mixBlock(std::span<const TrackBufferView> tracks,
                     std::span<const TrackMixParams> params,
                     float* outStereoInterleaved,
                     std::size_t numFrames) const noexcept {
    if (tracks.size() != params.size() || tracks.size() > kMaxTracks ||
        outStereoInterleaved == nullptr || numFrames == 0) {
        return;
    }

    bool anySolo = false;
    for (const auto& p : params) {
        if (p.solo) {
            anySolo = true;
            break;
        }
    }

    std::fill_n(outStereoInterleaved, 2 * numFrames, 0.0f);

    for (std::size_t trackIdx = 0; trackIdx < tracks.size(); ++trackIdx) {
        const auto& track = tracks[trackIdx];
        const auto& param = params[trackIdx];

        if (track.data == nullptr || track.numFrames < numFrames ||
            track.channels == 0 || track.channels > 2) {
            continue;
        }

        bool isActive = false;
        if (anySolo) {
            isActive = param.solo;
        } else {
            isActive = !param.muted;
        }

        if (!isActive) {
            continue;
        }

        const float trackGain =
            (param.gain >= 0.0f && isFinite(param.gain)) ? param.gain : 0.0f;
        if (trackGain == 0.0f) {
            continue;
        }

        const auto [panLeft, panRight] = computePanGains(param.pan);
        const float effectiveGainLeft = trackGain * panLeft * masterGain_;
        const float effectiveGainRight = trackGain * panRight * masterGain_;

        if (track.channels == 1) {
            for (std::size_t frame = 0; frame < numFrames; ++frame) {
                const float sample = sanitize(track.data[frame]);
                const std::size_t outIdx = 2 * frame;
                outStereoInterleaved[outIdx] += sample * effectiveGainLeft;
                outStereoInterleaved[outIdx + 1] += sample * effectiveGainRight;
            }
        } else if (track.channels == 2) {
            for (std::size_t frame = 0; frame < numFrames; ++frame) {
                const float inLeft = sanitize(track.data[2 * frame]);
                const float inRight = sanitize(track.data[2 * frame + 1]);
                const std::size_t outIdx = 2 * frame;
                outStereoInterleaved[outIdx] += inLeft * effectiveGainLeft;
                outStereoInterleaved[outIdx + 1] += inRight * effectiveGainRight;
            }
        }
    }
}

}  // namespace dsp