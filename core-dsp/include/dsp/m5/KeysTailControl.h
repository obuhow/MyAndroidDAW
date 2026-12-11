#pragma once

#include "dsp/m5/M5ControlProvider.h"
#include "dsp/m5/MicroTunerControl.h"
#include "dsp/m5/ModulationTimeline.h"
#include "dsp/m5/PitchShiftKernel.h"

namespace dsp::m5 {

struct KeysTailReturnConfig {
    float followAmount01 = 0.8f;
    float maxShiftCents = 30.0f;
    float returnLevelDb = -6.0f;
    float tailHpfHz = 250.0f;
    float tailLpfHz = 6000.0f;
    float holdMs = 400.0f;
    float releaseMs = 120.0f;

    bool operator==(const KeysTailReturnConfig &) const = default;
};

class KeysTailControl {
  public:
    static constexpr std::int64_t kMaxProjectSample = INT32_MAX;
    static constexpr double kNeutralCents = 1e-4;

    static bool supportedRate(int sampleRate) noexcept;
    static bool validateConfig(const KeysTailReturnConfig &config, int sampleRate) noexcept;
    static std::int64_t analysisSample(std::int64_t projectSample, int sampleRate) noexcept;
    static std::int64_t projectSample(std::int64_t analysisSample, int sampleRate) noexcept;

    // Offline cursor. A null or mismatched timeline is neutral. Timeline must outlive the cursor.
    bool prepare(const KeysTailReturnConfig &config, int sampleRate,
                 const ModulationTimeline *timeline, std::uint64_t expectedRevision) noexcept;
    bool prepare(const KeysTailReturnConfig &config, int sampleRate,
                 const ModulationControlProvider *provider,
                 std::uint64_t expectedRevision) noexcept;
    // Advance to just before sample, replaying history from 0. Use prepare to rewind.
    bool advanceTo(std::int64_t sample, PitchRenderCancellation cancellation = {}) noexcept;
    double tick() noexcept;
    double currentCents() const noexcept { return cents_; }

  private:
    MicroTunerControl tuner_;
    TimelineReader reader_;
    const ModulationControlProvider *provider_ = nullptr;
    KeysTailReturnConfig config_;
    int sampleRate_ = 48000;
    std::int64_t sample_ = 0;
    std::int64_t nextEvent_ = 0;
    std::int64_t analysisEnd_ = 0;
    std::int64_t holdSamples_ = 0;
    std::int64_t invalidSince_ = 0;
    double releaseFactor_ = 0.0;
    double cents_ = 0.0;
    bool valid_ = false;
};

} // namespace dsp::m5
