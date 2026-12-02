#include "dsp/Mixer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace dsp {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kHalfPi = kPi / 2.0f;

// Computes equal-power pan gains for left and right channels.
// pan: -1.0 = full left, 0.0 = center, +1.0 = full right
// Returns pair of (leftGain, rightGain)
inline std::pair<float, float> computePanGains(float pan) noexcept {
    // Clamp pan to [-1, 1]
    pan = std::clamp(pan, -1.0f, 1.0f);

    // Equal-power pan law: theta = (pan + 1) * pi/4
    // At pan = -1: theta = 0, L = cos(0) = 1, R = sin(0) = 0
    // At pan =  0: theta = pi/4, L = cos(pi/4) = 0.7071, R = sin(pi/4) = 0.7071
    // At pan = +1: theta = pi/2, L = cos(pi/2) = 0, R = sin(pi/2) = 1
    const float theta = (pan + 1.0f) * kPi / 4.0f;
    const float leftGain = std::cos(theta);
    const float rightGain = std::sin(theta);
    return {leftGain, rightGain};
}

// Checks if a float value is finite (not NaN or Inf)
inline bool isFinite(float value) noexcept {
    return std::isfinite(value);
}

// Sanitizes a float value: returns 0.0f for NaN/Inf, otherwise returns the value
inline float sanitize(float value) noexcept {
    return isFinite(value) ? value : 0.0f;
}

} // namespace

void Mixer::setMasterGain(float gain) noexcept {
    masterGain_ = (gain >= 0.0f && isFinite(gain)) ? gain : 1.0f;
}

void Mixer::mixBlock(std::span<const TrackBufferView> tracks,
                     std::span<const TrackMixParams> params,
                     float* outStereoInterleaved,
                     std::size_t numFrames) const noexcept {
    // Validate input
    if (tracks.size() != params.size() || tracks.size() > kMaxTracks ||
        outStereoInterleaved == nullptr || numFrames == 0) {
        return;
    }

    // Determine which tracks are active based on Solo/Mute logic
    // Solo has priority over Mute: if any track has solo=true, only solo tracks play
    bool anySolo = false;
    for (const auto& p : params) {
        if (p.solo) {
            anySolo = true;
            break;
        }
    }

    // Initialize output to silence
    std::fill_n(outStereoInterleaved, 2 * numFrames, 0.0f);

    // Process each track
    for (std::size_t trackIdx = 0; trackIdx < tracks.size(); ++trackIdx) {
        const auto& track = tracks[trackIdx];
        const auto& param = params[trackIdx];

        // Skip if track has no data or invalid parameters
        if (track.data == nullptr || track.numFrames < numFrames ||
            track.channels == 0 || track.channels > 2) {
            continue;
        }

        // Apply Solo/Mute logic
        bool isActive = false;
        if (anySolo) {
            // Solo mode: only tracks with solo=true are audible (mute is ignored for solo tracks)
            isActive = param.solo;
        } else {
            // Normal mode: tracks with mute=false are audible
            isActive = !param.muted;
        }

        if (!isActive) {
            continue;
        }

        // Validate and sanitize gain
        const float trackGain = (param.gain >= 0.0f && isFinite(param.gain)) ? param.gain : 0.0f;
        if (trackGain == 0.0f) {
            continue;  // Skip silent tracks
        }

        // Compute pan gains
        const auto [panLeft, panRight] = computePanGains(param.pan);

        // Effective gain including master gain
        const float effectiveGainLeft = trackGain * panLeft * masterGain_;
        const float effectiveGainRight = trackGain * panRight * masterGain_;

        if (track.channels == 1) {
            // Mono track: duplicate to both channels with pan
            for (std::size_t frame = 0; frame < numFrames; ++frame) {
                const float sample = sanitize(track.data[frame]);
                const std::size_t outIdx = 2 * frame;
                outStereoInterleaved[outIdx] += sample * effectiveGainLeft;
                outStereoInterleaved[outIdx + 1] += sample * effectiveGainRight;
            }
        } else if (track.channels == 2) {
            // Stereo track: balance/pan preserving stereo image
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

} // namespace dsp