#pragma once

#include "dsp/DynamicBiquadEQ.h"
#include "dsp/SidechainUnmasker.h"
#include "dsp/SmartReverb.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace dsp {

// POD snapshot of the style preset parameters consumed by the audio callback.
// All fields are plain data (no atomics) so the struct is trivially copyable
// and can be published through a triple buffer with an atomic index.
struct StyleSnapshotData {
    // Dynamic EQ (vocals).
    bool dynamicEqEnabled = false;
    bool styleDynamicEqEnabled = false;
    std::array<DynamicBandConfig, DynamicBiquadEQ::kMaxBands> dynamicEqBands{};
    std::array<DynamicBandConfig, DynamicBiquadEQ::kMaxBands> styleDynamicEqBands{};
    std::size_t dynamicEqBandCount = 0;
    std::size_t styleDynamicEqBandCount = 0;
    std::size_t dynamicBandCount = 0;
    std::size_t numDynamicBands = 0;
    std::size_t numDynamicEqBands = 0;

    // Unmasking (keys/synth).
    std::int32_t unmaskMode = 0;
    std::int32_t mode = 0;
    std::int32_t unmaskingMode = 0;
    std::int32_t styleUnmaskMode = 0;
    std::array<StaticCarveBand, SidechainUnmasker::kMaxBands> staticCarveBands{};
    std::array<StaticCarveBand, SidechainUnmasker::kMaxBands> styleStaticCarveBands{};
    std::size_t staticCarveBandCount = 0;
    std::size_t styleStaticCarveBandCount = 0;
    std::size_t numStaticBands = 0;
    std::size_t numStaticCarveBands = 0;
    std::array<SidechainBandConfig, SidechainUnmasker::kMaxBands> unmaskBands{};
    std::array<SidechainBandConfig, SidechainUnmasker::kMaxBands> styleUnmaskBands{};
    std::array<SidechainBandConfig, SidechainUnmasker::kMaxBands> sidechainBands{};
    std::array<SidechainBandConfig, SidechainUnmasker::kMaxBands> sideBands{};
    std::size_t unmaskBandCount = 0;
    std::size_t styleUnmaskBandCount = 0;
    std::size_t sidechainBandCount = 0;
    std::size_t numSidechainBands = 0;
    std::size_t numUnmaskBands = 0;

    // Smart reverb.
    bool smartReverbEnabled = false;
    bool reverbEnabled = false;
    bool styleSmartReverbEnabled = false;
    float wetHpfFreqHz = 500.0f;
    float styleWetHpfFreqHz = 500.0f;
    float wetLpfFreqHz = 6000.0f;
    float styleWetLpfFreqHz = 6000.0f;
    float preDelayMs = 25.0f;
    float stylePreDelayMs = 25.0f;
    float duckThresholdDb = -20.0f;
    float styleDuckThresholdDb = -20.0f;
    float duckRatio = 3.0f;
    float styleDuckRatio = 3.0f;
    float duckAttackMs = 5.0f;
    float styleDuckAttackMs = 5.0f;
    float duckReleaseMs = 150.0f;
    float styleDuckReleaseMs = 150.0f;
    float decayTime = 1.8f;
    float styleDecayTime = 1.8f;
    float damping = 0.3f;
    float styleDamping = 0.3f;
    float wetGainDb = -12.0f;
    float styleWetGainDb = -12.0f;
    float dryGainDb = 0.0f;
    float styleDryGainDb = 0.0f;

    // Intensity / bypass (style amount).
    float styleIntensity = 1.0f;
    bool styleBypass = false;

    // Master stereo reverb (ordinary reverb, not the style SmartReverb).
    ReverbParams masterReverb{};

    // Version index.
    std::uint64_t version = 0;
    std::uint64_t revision = 0;
    std::uint64_t seq = 0;
    std::uint64_t sequence = 0;
    std::uint64_t generation = 0;
    std::uint64_t ver = 0;
};

// One conversion for the live block and the export capture. SmartReverb keeps
// its established preset mapping; ordinary master reverb is the fallback.
inline SmartReverbParams reverbParamsFromSnapshot(const StyleSnapshotData &style) noexcept {
    SmartReverbParams params;
    params.masterReverb = style.masterReverb;
    params.reverb = style.masterReverb;
    params.enabled = style.smartReverbEnabled;
    if (params.enabled) {
        params.reverb.enabled = true;
        params.reverb.roomSize = std::clamp(style.decayTime / 4.0f, 0.0f, 1.0f);
        params.reverb.damping = style.damping;
        params.reverb.width = 1.0f;
        params.reverb.returnGain = std::clamp(std::pow(10.0f, style.wetGainDb / 20.0f), 0.0f, 1.5f);
        params.wetHpfFreqHz = style.wetHpfFreqHz;
        params.wetLpfFreqHz = style.wetLpfFreqHz;
        params.preDelayMs = style.preDelayMs;
        params.duckThresholdDb = style.duckThresholdDb;
        params.duckRatio = style.duckRatio;
        params.duckAttackMs = style.duckAttackMs;
        params.duckReleaseMs = style.duckReleaseMs;
    }
    return params;
}

// Single-producer/single-consumer triple buffer. The consumer owns its read
// slot until the next load; the producer never writes that slot. Export reads
// the control-side snapshot under the same serialization as the producer.
class StyleSnapshot : public StyleSnapshotData {
  public:
    using Data = StyleSnapshotData;

    static constexpr std::size_t kMaxBands = DynamicBiquadEQ::kMaxBands;
    static constexpr std::size_t kMaxDynamicBands = DynamicBiquadEQ::kMaxBands;
    static constexpr std::size_t kMaxUnmaskBands = SidechainUnmasker::kMaxBands;
    static constexpr std::size_t kMaxStaticBands = SidechainUnmasker::kMaxBands;

    StyleSnapshot() = default;
    StyleSnapshot(const StyleSnapshot &other) : StyleSnapshotData(other) {}
    StyleSnapshot &operator=(const StyleSnapshot &other) {
        StyleSnapshotData::operator=(other);
        return *this;
    }

    void publish(const StyleSnapshotData &s) {
        StyleSnapshotData copy = s;

        std::uint64_t v = copy.version;
        if (v == 0)
            v = copy.revision;
        if (v == 0)
            v = copy.seq;
        if (v == 0)
            v = copy.sequence;
        if (v == 0)
            v = copy.generation;
        if (v == 0)
            v = copy.ver;
        if (v == 0) {
            v = ++versionCounter_;
        } else {
            std::uint64_t cur = versionCounter_.load(std::memory_order_relaxed);
            if (v > cur)
                versionCounter_.store(v, std::memory_order_relaxed);
        }
        copy.version = copy.revision = copy.seq = copy.sequence = copy.generation = copy.ver = v;

        buffers_[writeIndex_] = copy;
        writeIndex_ =
            middleIndex_.exchange(writeIndex_ | kDirty, std::memory_order_acq_rel) & kIndexMask;
    }

    void publish(const StyleSnapshot &s) { publish(static_cast<const StyleSnapshotData &>(s)); }

    StyleSnapshotData load() const {
        if ((middleIndex_.load(std::memory_order_acquire) & kDirty) != 0) {
            readIndex_ = middleIndex_.exchange(readIndex_, std::memory_order_acq_rel) & kIndexMask;
        }
        return buffers_[readIndex_];
    }

    // Aliases for publish.
    void store(const StyleSnapshotData &s) { publish(s); }
    void store(const StyleSnapshot &s) { publish(s); }
    void write(const StyleSnapshotData &s) { publish(s); }
    void write(const StyleSnapshot &s) { publish(s); }
    void set(const StyleSnapshotData &s) { publish(s); }
    void set(const StyleSnapshot &s) { publish(s); }
    void update(const StyleSnapshotData &s) { publish(s); }
    void update(const StyleSnapshot &s) { publish(s); }
    void apply(const StyleSnapshotData &s) { publish(s); }
    void apply(const StyleSnapshot &s) { publish(s); }
    void swap(const StyleSnapshotData &s) { publish(s); }
    void swap(const StyleSnapshot &s) { publish(s); }

    // Aliases for load.
    StyleSnapshotData read() const { return load(); }
    StyleSnapshotData get() const { return load(); }
    StyleSnapshotData snapshot() const { return load(); }
    StyleSnapshotData current() const { return load(); }
    StyleSnapshotData active() const { return load(); }

  private:
    static constexpr std::size_t kDirty = 4;
    static constexpr std::size_t kIndexMask = 3;
    static_assert(std::atomic<std::size_t>::is_always_lock_free);
    std::array<StyleSnapshotData, 3> buffers_{};
    std::size_t writeIndex_ = 0;        // Producer-owned.
    mutable std::size_t readIndex_ = 1; // Consumer-owned.
    mutable std::atomic<std::size_t> middleIndex_{2};
    std::atomic<std::uint64_t> versionCounter_{0};
};

// Aliases (publisher).
using StyleSnapshotPublisher = StyleSnapshot;
using StyleSnapshotBuffer = StyleSnapshot;
using DoubleBufferedStyleSnapshot = StyleSnapshot;
using AtomicStyleSnapshot = StyleSnapshot;
using StylePresetSnapshot = StyleSnapshot;
using StylePresetSnapshotPublisher = StyleSnapshot;
using StylePresetSnapshotBuffer = StyleSnapshot;
using StyleParamsSnapshotPublisher = StyleSnapshot;
using StyleParamsPublisher = StyleSnapshot;

// Aliases (POD data).
using StyleSnapshotDataAlias = StyleSnapshotData;
using StylePresetSnapshotData = StyleSnapshotData;
using StyleParams = StyleSnapshotData;
using StyleParamsSnapshot = StyleSnapshotData;
using StylePresetParams = StyleSnapshotData;
using StylePreset = StyleSnapshotData;

} // namespace dsp
