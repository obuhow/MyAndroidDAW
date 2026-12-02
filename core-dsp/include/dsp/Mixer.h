#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace dsp {

// Forward declaration for WavFormat from WavFile.h
enum class WavFormat : std::uint16_t;

// Maximum number of tracks that can be mixed simultaneously.
// Fixed upper bound to avoid dynamic allocations in the real-time path.
constexpr std::size_t kMaxTracks = 16;

// Converts decibels to linear gain.
// Returns 0.0f for db <= -96.0f (effectively -inf).
constexpr float dbToLinear(float db) noexcept {
    if (db <= -96.0f) {
        return 0.0f;
    }
    return std::pow(10.0f, db / 20.0f);
}

struct TrackMixParams {
    float gain = 1.0f;          // Linear gain coefficient, must be >= 0.0f
    float pan = 0.0f;           // -1.0f = Left, 0.0f = Center, +1.0f = Right
    bool muted = false;         // Mute this track
    bool solo = false;          // Solo this track (overrides mute)
};

struct TrackBufferView {
    const float* data = nullptr;   // Interleaved audio data (channels = 1 or 2)
    std::uint32_t channels = 1;    // Number of channels (1 or 2)
    std::size_t numFrames = 0;     // Number of frames in the buffer
};

class Mixer final {
public:
    Mixer() = default;
    ~Mixer() = default;

    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;
    Mixer(Mixer&&) = delete;
    Mixer& operator=(Mixer&&) = delete;

    // Sets the master gain applied after mixing all tracks.
    // Must be >= 0.0f. Default is 1.0f.
    void setMasterGain(float gain) noexcept;

    // Mixes multiple tracks into a stereo interleaved output buffer.
    //
    // Parameters:
    //   tracks: Array of track buffer views (interleaved, 1 or 2 channels each)
    //   params: Array of mix parameters for each track (must match tracks size)
    //   outStereoInterleaved: Output buffer for stereo interleaved audio (2 * numFrames floats)
    //   numFrames: Number of frames to process per track
    //
    // Requirements:
    //   - tracks.size() == params.size() <= kMaxTracks
    //   - outStereoInterleaved must have capacity for 2 * numFrames floats
    //   - Each track's data must have capacity for channels * numFrames floats
    //   - noexcept, no allocations, no locks, no I/O (real-time safe)
    void mixBlock(std::span<const TrackBufferView> tracks,
                  std::span<const TrackMixParams> params,
                  float* outStereoInterleaved,
                  std::size_t numFrames) const noexcept;

private:
    float masterGain_ = 1.0f;
};

} // namespace dsp