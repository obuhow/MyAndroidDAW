#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace dsp {

struct OverdubConfig {
    std::int32_t sampleRate = 48000;
    std::int32_t framesPerBlock = 256;
    std::int32_t metronomeClickFrames = 4800; // duration of one click, ~100 ms @ 48 kHz
    float metronomeGainDb = -6.0f;
};

/**
 * Round-trip latency state for an overdub take.
 *
 * `autoOffsetFrames` is the automatic capture/playback offset estimated by the
 * control thread. It only contributes to `totalOffsetFrames()` when both
 * `autoEnabled` (user toggle) and `autoAvailable` (a valid timestamp pair was
 * observed) are true. `manualOffsetMs` always contributes, converted to frames
 * through `manualOffsetFrames()`, so a manual correction works even when the
 * automatic estimate is unavailable.
 */
struct LatencyState {
    std::int64_t autoOffsetFrames = 0;
    bool autoAvailable = false;
    bool autoEnabled = true;
    float manualOffsetMs = 0.0f;
    std::int32_t sampleRate = 48000;

    [[nodiscard]] std::int64_t manualOffsetFrames() const noexcept {
        return std::llround(static_cast<double>(manualOffsetMs) * static_cast<double>(sampleRate) /
                            1000.0);
    }

    [[nodiscard]] std::int64_t totalOffsetFrames() const noexcept {
        const std::int64_t automatic = (autoEnabled && autoAvailable) ? autoOffsetFrames : 0;
        return automatic + manualOffsetFrames();
    }
};

class OverdubEngine final {
  public:
    explicit OverdubEngine(const OverdubConfig &cfg = OverdubConfig{});
    ~OverdubEngine() = default;

    OverdubEngine(const OverdubEngine &) = delete;
    OverdubEngine &operator=(const OverdubEngine &) = delete;
    OverdubEngine(OverdubEngine &&) = delete;
    OverdubEngine &operator=(OverdubEngine &&) = delete;

    void processCapture(const float *inputInterleaved, std::int32_t frames,
                        std::int64_t captureFramePosition);

    void processPlayback(float *outputInterleaved, std::int32_t frames,
                         const float *const *playbackTrackBuffers, std::int32_t numTracks,
                         std::int64_t &metronomePhase, std::int64_t engineFramePosition);

    void updateLatencyState(const LatencyState &state);
    void setMetronomeEnabled(bool enabled) noexcept;
    void setMetronomeGainDb(float gainDb) noexcept;
    void setClickSound(const float *samples, std::int32_t numFrames);

    [[nodiscard]] std::int64_t computeClipStartFrame(std::int64_t engineFrameAtRecordStart) const;

    [[nodiscard]] LatencyState latencyState() const;
    [[nodiscard]] bool metronomeEnabled() const noexcept;
    [[nodiscard]] const OverdubConfig &config() const noexcept;

  private:
    OverdubConfig cfg_;
    mutable std::mutex latencyMutex_;
    LatencyState latencyState_{};
    std::atomic<bool> metronomeEnabled_{false};
    float metronomeGainDb_ = -6.0f;
    std::vector<float> clickSamples_;
};

} // namespace dsp
