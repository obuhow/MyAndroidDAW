#pragma once

#include "dsp/DynamicBiquadEQ.h"
#include "dsp/m5/M5RenderIdentity.h"
#include "dsp/m5/RegisterEstimator.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

namespace dsp::m5 {

class ModulationTimeline;
class ModulationControlProvider;
class VoiceProfileDecisionTimeline;

struct VoiceProfileSection {
    std::int64_t startSample = 0;
    std::int64_t endSample = 0;
    VoiceProfileIdentity profile = VoiceProfileIdentity::Chest;
};

// The projection is prepared at a stopped boundary.  Its callback-facing state is
// fixed-size: profile selection never owns a vector and never changes the EQ
// topology while audio is running.
struct VoiceProfileProjectionConfig {
    // Bounded authored policy. Sections must be ordered and nonoverlapping.
    static constexpr std::size_t kMaxSections = 128;
    bool enabled = false;
    // Explicit Manual with no selected ID maps to ManualUnspecified, never Auto.
    RegisterEstimator::Mode mode = RegisterEstimator::Mode::Auto;
    double sampleRate = 48000.0;
    std::uint64_t revision = 0;

    VoiceProfile chest{};
    VoiceProfile falsetto{};
    bool hasChest = false;
    bool hasFalsetto = false;

    std::size_t baseBandCount = 0;
    std::array<DynamicBandConfig, DynamicBiquadEQ::kMaxBands> baseBands{};
    std::size_t sectionCount = 0;
    std::array<VoiceProfileSection, kMaxSections> sections{};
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
    VoiceProfileObservation processPrepared(float *left, float *right,
                                            const VoiceProfileDecisionTimeline &timeline,
                                            std::int64_t sampleIndex) noexcept;

    // Processing-thread only. Cross-thread publication belongs to the native
    // status owner; this accessor is not a concurrent UI snapshot.
    [[nodiscard]] const VoiceProfileObservation &lastObservation() const noexcept {
        return lastObservation_;
    }
    [[nodiscard]] std::size_t allocatedBufferBytes() const noexcept;

  private:
    friend class VoiceProfileDecisionTimeline;

    struct DecisionPolicy {
        bool prepare(const VoiceProfileProjectionConfig &config) noexcept;
        VoiceProfileObservation observe(const ModulationFrame &frame, std::int64_t sample,
                                        std::int64_t *spanEnd = nullptr) noexcept;

        bool enabled = false;
        RegisterEstimator::Mode mode = RegisterEstimator::Mode::Auto;
        std::uint64_t revision = 0;
        RegisterEstimator estimator{};
        bool hasChest = false;
        bool hasFalsetto = false;
        bool chestUsesBase = true;
        bool falsettoUsesBase = true;
        RegisterEstimator::Mode previousMode = RegisterEstimator::Mode::Auto;
        std::size_t sectionCount = 0;
        std::array<VoiceProfileSection, VoiceProfileProjectionConfig::kMaxSections> sections{};
    };

    static void setBands(DynamicBiquadEQ &eq, const VoiceProfile *profile, std::size_t count,
                         const std::array<DynamicBandConfig, DynamicBiquadEQ::kMaxBands> &bands,
                         double sampleRate) noexcept;
    VoiceProfileObservation applyObservation(float *left, float *right,
                                             VoiceProfileObservation observation) noexcept;

    DecisionPolicy policy_{};
    DynamicBiquadEQ baseEq_{};
    DynamicBiquadEQ chestEq_{};
    DynamicBiquadEQ falsettoEq_{};
    std::int64_t previousSample_ = -1;
    VoiceProfileObservation lastObservation_{};
};

class VoiceProfileDecisionTimeline final {
  public:
    // Non-RT. The owner supplies the current project source revision, expected
    // feature revision and admitted event storage. An incomplete trace is never returned.
    [[nodiscard]] static std::optional<VoiceProfileDecisionTimeline>
    build(VoiceProfileProjectionConfig config, const ModulationTimeline &timeline,
          std::uint64_t sourceRevision, std::uint64_t modulationRevision,
          std::size_t eventBudgetBytes);

    // Worker-side read of a finalized feature provider. A failed or stale frame read
    // rejects the trace; a successfully read, unvoiced frame is ordinary evidence.
    [[nodiscard]] static std::optional<VoiceProfileDecisionTimeline>
    build(VoiceProfileProjectionConfig config, const ModulationControlProvider &features,
          const M5RenderIdentity &identity, std::size_t eventBudgetBytes,
          const std::atomic_bool *cancel = nullptr);

    // Absolute project sample lookup, including a first read after a cold seek.
    // The prepared trace must stay alive for every reader.
    [[nodiscard]] VoiceProfileObservation at(std::int64_t sample) const noexcept;
    [[nodiscard]] std::size_t storageBytes() const noexcept;
    [[nodiscard]] bool matches(const M5RenderIdentity &identity) const noexcept {
        return identity_ == identity;
    }

  private:
    std::unique_ptr<VoiceProfileObservation[]> events_;
    std::size_t size_ = 0;
    M5RenderIdentity identity_{};
};

} // namespace dsp::m5
