#pragma once

#include "dsp/m5/M5Control.h"
#include "dsp/m5/ModulationTimeline.h"

#include "dsp/DynamicBiquadEQ.h"
#include "dsp/VoiceAnalyzer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace dsp::m5 {

enum class VoiceProfileIdentity { Chest, Falsetto };

using VoiceProfileKind = VoiceProfileIdentity;
using ProfileIdentity = VoiceProfileIdentity;
using ProfileId = VoiceProfileIdentity;
using VoiceProfileType = VoiceProfileIdentity;

using VoiceAnalysis = ::dsp::VoiceAnalysis;

struct VoiceProfileCalibrationDiagnostics {
    std::size_t totalFrames = 0;
    std::size_t eligibleFrames = 0;
    std::size_t rejectedFrames = 0;
    std::int64_t eligibleSpanSamples = 0;
    std::array<double, 4> medians{};
    std::array<double, 4> robustScales{};
};

struct VoiceProfileCalibrationResult;
struct VoiceProfile {
    enum class Id { Chest, Falsetto };
    enum class Identity { Chest, Falsetto };
    enum class Kind { Chest, Falsetto };
    enum class Type { Chest, Falsetto };
    enum class Profile { Chest, Falsetto };

    VoiceProfileIdentity identity = VoiceProfileIdentity::Chest;
    bool present = false;
    bool calibrated = false;

    static constexpr std::size_t kNameCapacity = 64;
    std::array<char, kNameCapacity> displayName{};

    std::size_t formantCount = 0;
    std::array<double, 3> formants{};

    bool boom = false;
    bool resonance = false;
    bool sibilance = false;

    static constexpr std::size_t kMaxBands = 8;
    std::size_t dynamicBandCount = 0;
    std::array<DynamicBandConfig, kMaxBands> dynamicBands{};
    std::size_t staticCarveBandCount = 0;
    std::array<StaticCarveBand, kMaxBands> staticCarveBands{};
    std::size_t sidechainBandCount = 0;
    std::array<SidechainBandConfig, kMaxBands> sidechainBands{};

    std::size_t totalFrameCount = 0;
    std::size_t eligibleFrameCount = 0;
    std::size_t rejectedFrameCount = 0;

    std::array<double, 4> mu{};
    std::array<double, 4> sigma{};
    std::array<double, 4> center{};
    std::array<double, 4> scale{};
    std::array<double, 4> featureMedians{};
    std::array<double, 4> robustScales{};
    std::array<double, 4> medians{};
    std::array<double, 4> scales{};

    std::uint64_t sourceRevision = 0;
    double sampleRate = 48000.0;

    bool valid() const noexcept;
    static bool validate(const VoiceProfile &p, std::string *error = nullptr) noexcept;

    static VoiceProfileCalibrationResult calibrate(const ModulationTimeline &timeline,
                                                   VoiceProfileIdentity identity,
                                                   const VoiceAnalysis *analysis = nullptr);
    static VoiceProfileCalibrationResult calibrate(const std::vector<ModulationFrame> &frames,
                                                   double sampleRate, VoiceProfileIdentity identity,
                                                   const VoiceAnalysis *analysis = nullptr);
    static VoiceProfileCalibrationResult calibrate(const float *pcm, std::size_t count,
                                                   double sampleRate, VoiceProfileIdentity identity,
                                                   const VoiceAnalysis *analysis = nullptr,
                                                   const ModulationTimeline *timeline = nullptr);

    void setDisplayName(const char *name) noexcept;
};

struct VoiceProfileCalibrationResult {
    bool ok = false;
    std::string error;
    VoiceProfile profile{};
    VoiceProfileCalibrationDiagnostics diagnostics{};
};

class VoiceProfileCalibrator {
  public:
    // Non-RT T1 input: 48 kHz, nonnegative strictly increasing frame indices
    // and one revision (zero remains valid for unversioned raw-frame callers).
    // Invalid timelines are rejected; accepted provenance is retained in the
    // result, but is not authority to activate Auto or publish into a project.
    static VoiceProfileCalibrationResult calibrate(const ModulationTimeline &timeline,
                                                   VoiceProfileIdentity identity,
                                                   const VoiceAnalysis *analysis = nullptr);

    static VoiceProfileCalibrationResult calibrate(const std::vector<ModulationFrame> &frames,
                                                   double sampleRate, VoiceProfileIdentity identity,
                                                   const VoiceAnalysis *analysis = nullptr);

    static VoiceProfileCalibrationResult calibrate(const float *pcm, std::size_t count,
                                                   double sampleRate, VoiceProfileIdentity identity,
                                                   const VoiceAnalysis *analysis = nullptr,
                                                   const ModulationTimeline *timeline = nullptr);
};

VoiceProfileCalibrationResult calibrateVoiceProfile(const ModulationTimeline &timeline,
                                                    VoiceProfileIdentity identity,
                                                    const VoiceAnalysis *analysis = nullptr);

VoiceProfileCalibrationResult calibrateVoiceProfile(const std::vector<ModulationFrame> &frames,
                                                    double sampleRate,
                                                    VoiceProfileIdentity identity,
                                                    const VoiceAnalysis *analysis = nullptr);

VoiceProfileCalibrationResult calibrateVoiceProfile(const float *pcm, std::size_t count,
                                                    double sampleRate,
                                                    VoiceProfileIdentity identity,
                                                    const VoiceAnalysis *analysis = nullptr,
                                                    const ModulationTimeline *timeline = nullptr);

struct VoiceProfileCalibration {
    static VoiceProfileCalibrationResult build(const ModulationTimeline &timeline,
                                               VoiceProfileIdentity identity,
                                               const VoiceAnalysis *analysis = nullptr) {
        return VoiceProfileCalibrator::calibrate(timeline, identity, analysis);
    }
    static VoiceProfileCalibrationResult build(const std::vector<ModulationFrame> &frames,
                                               double sampleRate, VoiceProfileIdentity identity,
                                               const VoiceAnalysis *analysis = nullptr) {
        return VoiceProfileCalibrator::calibrate(frames, sampleRate, identity, analysis);
    }
    static VoiceProfileCalibrationResult build(const float *pcm, std::size_t count,
                                               double sampleRate, VoiceProfileIdentity identity,
                                               const VoiceAnalysis *analysis = nullptr,
                                               const ModulationTimeline *timeline = nullptr) {
        return VoiceProfileCalibrator::calibrate(pcm, count, sampleRate, identity, analysis,
                                                 timeline);
    }
};

} // namespace dsp::m5
