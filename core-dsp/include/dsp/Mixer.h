#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace dsp {

enum class WavFormat : std::uint16_t;

constexpr std::size_t kMaxTracks = 16;

constexpr float dbToLinear(float db) noexcept {
    if (db <= -96.0f) {
        return 0.0f;
    }
    return std::pow(10.0f, db / 20.0f);
}

struct TrackMixParams {
    float gain = 1.0f;
    float pan = 0.0f;
    bool muted = false;
    bool solo = false;
};

struct TrackBufferView {
    const float* data = nullptr;
    std::uint32_t channels = 1;
    std::size_t numFrames = 0;
};

class Mixer final {
 public:
    Mixer() = default;
    ~Mixer() = default;

    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;
    Mixer(Mixer&&) = delete;
    Mixer& operator=(Mixer&&) = delete;

    void setMasterGain(float gain) noexcept;

    void mixBlock(std::span<const TrackBufferView> tracks,
                  std::span<const TrackMixParams> params,
                  float* outStereoInterleaved,
                  std::size_t numFrames) const noexcept;

 private:
    float masterGain_ = 1.0f;
};

}  // namespace dsp