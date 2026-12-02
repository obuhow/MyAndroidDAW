#pragma once

#include "dsp/TempoGrid.h"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace dsp {

class Metronome final {
  public:
    Metronome() noexcept = default;
    ~Metronome() = default;

    Metronome(const Metronome &) = delete;
    Metronome &operator=(const Metronome &) = delete;
    Metronome(Metronome &&) = delete;
    Metronome &operator=(Metronome &&) = delete;

    void setEnabled(bool enabled) noexcept;
    bool isEnabled() const noexcept;
    void setBpm(double bpm) noexcept;
    double bpm() const noexcept;
    void setTimeSignature(TimeSignature sig) noexcept;
    TimeSignature timeSignature() const noexcept;
    void setGain(float gain) noexcept;
    float gain() const noexcept;

    void prepare(double sampleRate) noexcept;
    void reset() noexcept;
    void mixIntoStereo(float *outStereoInterleaved, std::size_t numFrames,
                       std::int64_t startFrame) noexcept;

  private:
    struct ClickState {
        std::uint32_t sampleIndex = 0;
        std::uint32_t length = 0;
        double frequency = 1000.0;
        float amplitude = 0.0F;
        bool active = false;
    };

    void startClick(std::int64_t beatIndex, std::uint32_t numerator) noexcept;

    double sampleRate_ = 48000.0;
    std::atomic<bool> enabled_{false};
    std::atomic<double> bpm_{kDefaultBpm};
    std::atomic<std::uint64_t> timeSignature_{(std::uint64_t{4} << 32U) | 4U};
    std::atomic<float> gain_{0.5F};
    ClickState click_;
};

static_assert(std::atomic<bool>::is_always_lock_free);
static_assert(std::atomic<double>::is_always_lock_free);
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
static_assert(std::atomic<float>::is_always_lock_free);

} // namespace dsp
