#pragma once
#include "dsp/StyleSnapshot.h"
#include <cstddef>
#include <span>
namespace dsp {
bool stageStylePreset(StyleSnapshotData &candidate, std::span<const float> dynamic,
                      std::span<const float> unmask, std::span<const float> reverb,
                      bool dynamicEnabled, bool unmaskEnabled, std::int32_t mode,
                      bool reverbEnabled) noexcept;
[[nodiscard]] bool isStylePresetPayloadShapeValid(std::size_t dynamicSize, std::size_t unmaskSize,
                                                  std::size_t reverbSize) noexcept;
bool applyStylePresetTransaction(StyleSnapshotData &current, StyleSnapshot &publisher,
                                 std::span<const float> dynamic, std::span<const float> unmask,
                                 std::span<const float> reverb, bool dynamicEnabled,
                                 bool unmaskEnabled, std::int32_t mode,
                                 bool reverbEnabled) noexcept;
} // namespace dsp
