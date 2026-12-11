#pragma once

#include "dsp/SignalPath.h" // Existing effectiveReverbMode and legacy parameter selection.
#include "dsp/m5/KeysTailControl.h"

#include <array>
#include <optional>

namespace dsp::m5 {

struct KeysWetConfig {
    SmartReverbParams reverb{};
    KeysTailReturnConfig tail{};
    bool styleBypass = false;
    bool tailEnabled = false; // A/B: false preserves the isolated, ordinary wet return.
};

struct KeysWetChange {
    std::int64_t sample = 0;
    KeysWetConfig config{};
};

class KeysWetRouting {
  public:
    static constexpr std::size_t kMaxGenerations = 4;
    static constexpr double kInaudibleWeight = 1e-7;

    struct Generation {
        KeysWetConfig config;
        std::int64_t startSample;
        std::int64_t retireSample;
        std::int64_t releaseFrames;
    };

    static bool validateConfig(const KeysWetConfig &config, int sampleRate) noexcept;
    static double retirementGain(const Generation &generation, std::int64_t sample) noexcept;

    // Offline scheduler. Start with the first snapshot, then supply only changes.
    // A missing bass (-1) retains the last valid bass. A rejection leaves state and
    // retired unchanged. Call finish at the exclusive render end.
    // Sequential rendering visits each retired generation separately, so no
    // live-generation capacity is consumed by overlapping release intervals.
    enum class Scheduling { Concurrent, Sequential };
    explicit KeysWetRouting(int sampleRate, Scheduling scheduling = Scheduling::Concurrent) noexcept
        : sampleRate_(sampleRate), scheduling_(scheduling) {}
    bool update(std::int64_t sample, const KeysWetConfig *config, int bassMidiNote,
                std::optional<Generation> &retired) noexcept;
    std::optional<Generation> finish(std::int64_t endSample) const noexcept;

    // One prepared wet processor per rendered generation. No access to the
    // master return or other sources; the duck key is detector-only.
    class Reverb {
      public:
        bool prepare(const KeysWetConfig &config, int sampleRate);
        void process(std::span<float> wet, std::span<const float> duckKey = {}) noexcept;

      private:
        StereoReverb stereo_;
        SmartReverb smart_;
        ReverbMode mode_ = ReverbMode::Off;
    };

  private:
    int sampleRate_;
    Scheduling scheduling_;
    int bassMidiNote_ = -1;
    std::int64_t lastUpdate_ = -1;
    KeysWetConfig config_{};
    std::optional<std::int64_t> activeStart_;
    std::array<std::int64_t, kMaxGenerations> retirementEnds_{};
};

} // namespace dsp::m5
