#pragma once

#include "dsp/m5/HarmonicContext.h"

namespace dsp::m5 {

class SympatheticResonator {
  public:
    static constexpr int kMinMidi = 33;
    static constexpr int kMaxMidi = 115;
    static constexpr std::size_t kMaxVoices = 8;

    struct Config {
        int sampleRate = 48000;
        int maxVoices = 8;
        double q = 160;
        double wetGainDb = -18;
        double modeCents = 0;
        bool enabled = false;

        bool operator==(const Config &) const noexcept = default;
    };

    // The same fixed-coefficient modal section used by each voice.
    struct ModalCoefficients {
        double k = 0;
        double a1 = 0;
        double a2 = 0;
        static bool design(double hz, double q, int sampleRate, ModalCoefficients &out) noexcept;
    };

    struct ModalState {
        double x2 = 0;
        double x1 = 0;
        double y2 = 0;
        double y1 = 0;
        double tick(double x, const ModalCoefficients &coefficients) noexcept;
    };

    struct Mode {
        int midi = -1;
        double weight = 0;
        double target = 0;
        bool feeding = false;
    };

    struct Diagnostics {
        std::array<Mode, kMaxVoices> active{};
        std::array<Mode, kMaxVoices> retiring{};
        double bypass = 0;
    };

    // Call at a stopped boundary; failure leaves the current configuration intact.
    bool prepare(const Config &config) noexcept;
    void reset() noexcept;
    void setEnabled(bool enabled) noexcept { enabled_ = enabled; }
    void setRevision(std::uint64_t revision) noexcept;
    // Supply events at the first affected project sample, including a neutral
    // event when the applicable frame ends. The event is consumed synchronously.
    void updateContext(const HarmonicContextFrame &frame, std::int64_t sample) noexcept;
    // All four buffers describe the same span; wet outputs do not alias inputs.
    void process(const float *vocalLeft, const float *vocalRight, float *wetLeft, float *wetRight,
                 std::size_t frames) noexcept;
    Diagnostics diagnostics() const noexcept;
    static constexpr int latencySamples() noexcept { return 0; }

  private:
    struct Voice {
        Mode mode{};
        std::array<ModalState, 2> state{};
    };

    void reconcile() noexcept;

    Config config_{};
    std::uint64_t revision_ = 0;
    std::array<ModalCoefficients, kMaxMidi - kMinMidi + 1> bank_{};
    std::array<Voice, kMaxVoices> active_{};
    std::array<Voice, kMaxVoices> retiring_{};
    std::array<Mode, kMaxVoices> desired_{};
    std::array<double, 5> hpf_{};
    std::array<std::array<double, 4>, 2> hpfState_{};
    double attack_ = 0;
    double release_ = 0;
    double gain_ = 0;
    int bypassSamples_ = 1;
    int bypassPhase_ = 0;
    bool enabled_ = false;
    bool prepared_ = false;
    bool pending_ = false;
};

} // namespace dsp::m5
