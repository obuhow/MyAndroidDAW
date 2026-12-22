#pragma once

#include "dsp/DynamicBiquadEQ.h"
#include "dsp/m5/RegisterEstimator.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace dsp::m5 {

// The projection is prepared at a stopped boundary.  Its callback-facing state is
// fixed-size: profile selection never owns a vector and never changes the EQ
// topology while audio is running.
struct VoiceProfileProjectionConfig {
    bool enabled = false;
    RegisterEstimator::Mode mode = RegisterEstimator::Mode::Auto;
    double sampleRate = 48000.0;
    std::uint64_t revision = 0;

    VoiceProfile chest{};
    VoiceProfile falsetto{};
    bool hasChest = false;
    bool hasFalsetto = false;

    std::size_t baseBandCount = 0;
    std::array<DynamicBandConfig, DynamicBiquadEQ::kMaxBands> baseBands{};
};

struct VoiceProfileObservation {
    std::int64_t sampleIndex = -1;
    std::uint64_t revision = 0;
    RegisterEstimator::Result registerResult{};
    double pitchConfidence = 0.0;
    VoiceProfileIdentity effectiveProfile = VoiceProfileIdentity::Chest;
    bool profileApplied = false;
    bool usingBaseBands = true;
};

// Single publisher, any number of readers. Every payload word is atomic: a
// rejected read never races with the publisher under the C++ memory model.
// Publish once per block, rather than once per sample. Readers make at most
// three attempts and leave their destination unchanged when a write overlaps.
class VoiceProfileObservationSnapshot final {
  public:
    void publish(const VoiceProfileObservation &observation) noexcept;
    [[nodiscard]] bool tryRead(VoiceProfileObservation &observation) const noexcept;

  private:
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    std::atomic<std::uint64_t> sequence_{0};
    std::array<std::atomic<std::uint64_t>, 7> words_{};
};

class VoiceProfileProjection final {
  public:
    VoiceProfileProjection() noexcept;

    // Non-RT preparation.  The three EQ instances are fully configured here;
    // process() only selects an already prepared instance.
    bool prepare(const VoiceProfileProjectionConfig &config) noexcept;
    void reset() noexcept;

    VoiceProfileObservation process(float *left, float *right, const ModulationFrame &frame,
                                    std::int64_t sampleIndex) noexcept;

    // Processing-thread only. Cross-thread publication belongs to the native
    // status owner; this accessor is not a concurrent UI snapshot.
    [[nodiscard]] const VoiceProfileObservation &lastObservation() const noexcept {
        return lastObservation_;
    }
    [[nodiscard]] std::size_t allocatedBufferBytes() const noexcept;

  private:
    static bool usable(const VoiceProfile &profile) noexcept;
    static void setBands(DynamicBiquadEQ &eq, const VoiceProfile *profile, std::size_t count,
                         const std::array<DynamicBandConfig, DynamicBiquadEQ::kMaxBands> &bands,
                         double sampleRate) noexcept;

    bool enabled_ = false;
    RegisterEstimator::Mode mode_ = RegisterEstimator::Mode::Auto;
    std::uint64_t revision_ = 0;
    RegisterEstimator estimator_{};
    DynamicBiquadEQ baseEq_{};
    DynamicBiquadEQ chestEq_{};
    DynamicBiquadEQ falsettoEq_{};
    bool hasChest_ = false;
    bool hasFalsetto_ = false;
    bool chestUsesBase_ = true;
    bool falsettoUsesBase_ = true;
    std::int64_t previousSample_ = -1;
    VoiceProfileObservation lastObservation_{};
};

} // namespace dsp::m5
