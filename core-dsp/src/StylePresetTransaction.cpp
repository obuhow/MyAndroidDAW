#include "dsp/StylePresetTransaction.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
namespace dsp {
bool isStylePresetPayloadShapeValid(std::size_t dynamicSize, std::size_t unmaskSize,
                                    std::size_t reverbSize) noexcept {
    constexpr std::size_t kRecordSize = 8;
    return dynamicSize % kRecordSize == 0 && unmaskSize % kRecordSize == 0 &&
           dynamicSize <= DynamicBiquadEQ::kMaxBands * kRecordSize &&
           unmaskSize <= SidechainUnmasker::kMaxBands * kRecordSize && reverbSize == 11;
}

bool stageStylePreset(StyleSnapshotData &current, std::span<const float> dynamic,
                      std::span<const float> unmask, std::span<const float> reverb,
                      bool dynamicEnabled, bool unmaskEnabled, std::int32_t mode,
                      bool reverbEnabled) noexcept {
    constexpr std::size_t kDynamicRecord = 8;
    constexpr std::size_t kUnmaskRecord = 8;
    const auto finite = [](std::span<const float> values) {
        return std::all_of(values.begin(), values.end(),
                           [](float value) { return std::isfinite(value); });
    };
    if (!isStylePresetPayloadShapeValid(dynamic.size(), unmask.size(), reverb.size()) ||
        (mode != 1 && mode != 2) || !finite(dynamic) || !finite(unmask) || !finite(reverb))
        return false;
    const auto inRange = [](float v, float lo, float hi) { return v >= lo && v <= hi; };
    for (std::size_t i = 0; i < dynamic.size(); i += kDynamicRecord) {
        if (!inRange(dynamic[i], 20, 20000) || !inRange(dynamic[i + 1], .1f, 20) ||
            !inRange(dynamic[i + 2], -60, 0) || !inRange(dynamic[i + 3], .1f, 20) ||
            !inRange(dynamic[i + 4], .1f, 200) || !inRange(dynamic[i + 5], 1, 2000) ||
            !inRange(dynamic[i + 6], -24, 12) || (dynamic[i + 7] != 0 && dynamic[i + 7] != 1))
            return false;
    }
    const bool staticCarve = mode == static_cast<std::int32_t>(UnmaskingMode::StaticCarve);
    const float minCut = staticCarve ? -12.0f : -18.0f;
    for (std::size_t i = 0; i < unmask.size(); i += kUnmaskRecord) {
        if (!inRange(unmask[i], 200, 8000) || !inRange(unmask[i + 1], .5f, 10) ||
            !inRange(unmask[i + 2], -60, 0) || !inRange(unmask[i + 3], 1, 20) ||
            !inRange(unmask[i + 4], .5f, 200) || !inRange(unmask[i + 5], 5, 1000) ||
            !inRange(unmask[i + 6], minCut, 0) || (unmask[i + 7] != 0 && unmask[i + 7] != 1))
            return false;
    }
    const std::array<std::pair<float, float>, 11> ranges{{{20, 2000},
                                                          {1000, 20000},
                                                          {0, 200},
                                                          {-60, 0},
                                                          {.1f, 20},
                                                          {.1f, 200},
                                                          {1, 2000},
                                                          {.1f, 20},
                                                          {0, 1},
                                                          {-60, 12},
                                                          {-60, 12}}}; // Legacy dryGainDb.
    for (std::size_t i = 0; i < ranges.size(); ++i)
        if (!inRange(reverb[i], ranges[i].first, ranges[i].second))
            return false;

    auto next = current;
    next.dynamicEqEnabled = next.styleDynamicEqEnabled = dynamicEnabled;
    next.dynamicEqBandCount = next.styleDynamicEqBandCount = dynamic.size() / kDynamicRecord;
    next.dynamicBandCount = next.numDynamicBands = next.numDynamicEqBands =
        dynamic.size() / kDynamicRecord;
    next.unmaskMode = next.mode = next.unmaskingMode = next.styleUnmaskMode =
        unmaskEnabled ? mode : 0;
    next.unmaskBandCount = next.styleUnmaskBandCount = next.sidechainBandCount =
        next.numSidechainBands = next.numUnmaskBands = unmask.size() / kUnmaskRecord;
    next.staticCarveBandCount = next.styleStaticCarveBandCount = next.numStaticBands =
        next.numStaticCarveBands = unmaskEnabled && staticCarve ? unmask.size() / kUnmaskRecord : 0;
    for (auto &band : next.staticCarveBands)
        band = {};
    for (auto &band : next.styleStaticCarveBands)
        band = {};
    for (auto &band : next.dynamicEqBands)
        band = {};
    for (auto &band : next.styleDynamicEqBands)
        band = {};
    for (auto &band : next.unmaskBands)
        band = {};
    for (auto &band : next.styleUnmaskBands)
        band = {};
    for (auto &band : next.sidechainBands)
        band = {};
    for (auto &band : next.sideBands)
        band = {};
    for (std::size_t i = 0; i < next.dynamicEqBandCount; ++i) {
        const auto p = i * kDynamicRecord;
        dsp::DynamicBandConfig b{dynamic[p],     dynamic[p + 1],     dynamic[p + 2],
                                 dynamic[p + 3], dynamic[p + 4],     dynamic[p + 5],
                                 dynamic[p + 6], dynamic[p + 7] != 0};
        next.dynamicEqBands[i] = next.styleDynamicEqBands[i] = b;
    }
    for (std::size_t i = 0; i < next.unmaskBandCount; ++i) {
        const auto p = i * kUnmaskRecord;
        dsp::SidechainBandConfig b{unmask[p],     unmask[p + 1],      unmask[p + 2],
                                   unmask[p + 3], unmask[p + 4],      unmask[p + 5],
                                   unmask[p + 6], unmask[p + 7] != 0, 1.0f};
        next.unmaskBands[i] = next.styleUnmaskBands[i] = next.sidechainBands[i] =
            next.sideBands[i] = b;
        if (next.staticCarveBandCount != 0) {
            const dsp::StaticCarveBand carve{b.frequencyHz, b.maxReductionDb, b.q, b.isActive};
            next.staticCarveBands[i] = next.styleStaticCarveBands[i] = carve;
        }
    }
    next.smartReverbEnabled = next.reverbEnabled = next.styleSmartReverbEnabled = reverbEnabled;
    next.wetHpfFreqHz = next.styleWetHpfFreqHz = reverb[0];
    next.wetLpfFreqHz = next.styleWetLpfFreqHz = reverb[1];
    next.preDelayMs = next.stylePreDelayMs = reverb[2];
    next.duckThresholdDb = next.styleDuckThresholdDb = reverb[3];
    next.duckRatio = next.styleDuckRatio = reverb[4];
    next.duckAttackMs = next.styleDuckAttackMs = reverb[5];
    next.duckReleaseMs = next.styleDuckReleaseMs = reverb[6];
    next.decayTime = next.styleDecayTime = reverb[7];
    next.damping = next.styleDamping = reverb[8];
    next.wetGainDb = next.styleWetGainDb = reverb[9];
    current = next;
    return true;
}

bool applyStylePresetTransaction(StyleSnapshotData &current, StyleSnapshot &publisher,
                                 std::span<const float> dynamic, std::span<const float> unmask,
                                 std::span<const float> reverb, bool dynamicEnabled,
                                 bool unmaskEnabled, std::int32_t mode,
                                 bool reverbEnabled) noexcept {
    if (!stageStylePreset(current, dynamic, unmask, reverb, dynamicEnabled, unmaskEnabled, mode,
                          reverbEnabled))
        return false;
    publisher.publish(current);
    return true;
}
} // namespace dsp
