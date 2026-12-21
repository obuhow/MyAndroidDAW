#pragma once

#include "dsp/m5/GhostHarmonySelector.h"

namespace dsp::m5 {

class GhostHarmony {
  public:
    struct Config {
        int sampleRate = 48000;
        double levelDb = -27;
        double releaseMs = 600;
        bool enabled = false;
        double lpfHz = 3000;
        bool operator==(const Config &) const = default;
    };

    struct OscillatorStatus {
        int midi = -1;
        double phase = 0;
        double amplitude = 0;
    };

    bool prepare(const Config &config) noexcept;
    void reset() noexcept;
    void setRevision(std::uint64_t revision) noexcept;
    void setEnabled(bool enabled) noexcept { enabled_ = enabled; }
    // A command is the selector's result for this sample. For constant control
    // blocks the caller may reuse a command known to remain valid throughout.
    float tick(const GhostCommand &command) noexcept;
    void process(const GhostCommand *commands, float *wetLeft, float *wetRight,
                 std::size_t frames) noexcept;
    std::array<OscillatorStatus, 2> diagnostics() const noexcept;
    static constexpr int latencySamples() noexcept { return 0; }

  private:
    static constexpr int kSineEntries = 4096;
    static constexpr int kCentsEntries = 401;
    static constexpr int kLimiterEntries = 4097;
    struct Oscillator {
        OscillatorStatus status{};
        double phaseStep = 0;
        double target = 0;
    };

    double sampleSine(double phase) const noexcept;
    double render(Oscillator &voice, bool retiring) const noexcept;
    void accept(const GhostCommand &command) noexcept;

    std::array<double, kSineEntries + 1> sine_{};
    std::array<double, kCentsEntries> centsRatios_{};
    std::array<double, 37> midiSteps_{};
    std::array<double, kLimiterEntries> limiter_{};
    std::array<double, 5> hpf_{};
    std::array<double, 5> lpf_{};
    std::array<double, 4> hpfState_{};
    std::array<double, 4> lpfState_{};
    std::array<Oscillator, 2> voices_{};
    std::uint64_t revision_ = 0;
    double attack_ = 0;
    double release_ = 0;
    double gain_ = 0;
    int active_ = -1;
    int bypassSamples_ = 1;
    int bypassPhase_ = 0;
    bool enabled_ = false;
    bool prepared_ = false;
};

} // namespace dsp::m5
