#pragma once

#include "dsp/SignalPath.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <span>

namespace daw::jni {

inline constexpr bool validTrack(int index) noexcept {
    return index >= 0 && index < static_cast<int>(dsp::kMaxTracks);
}

inline constexpr bool validRole(int role) noexcept {
    return role >= static_cast<int>(dsp::TrackRole::Vocal) &&
           role <= static_cast<int>(dsp::TrackRole::Other);
}

inline constexpr bool validGeometry(std::int64_t start, std::int64_t trim,
                                    std::int64_t length) noexcept {
    const auto maxFrame = std::numeric_limits<std::int64_t>::max();
    return start >= 0 && trim >= 0 && length >= 0 && length <= maxFrame - start &&
           length <= maxFrame - trim;
}

inline constexpr bool validWavRate(std::int64_t rate, std::uint32_t blockAlign) noexcept {
    // RIFF byte rate is a 32-bit field, not an unconstrained product.
    return rate > 0 && blockAlign != 0 &&
           rate <= std::numeric_limits<std::uint32_t>::max() / blockAlign;
}

inline constexpr bool validArrayShape(int count, std::size_t maximum,
                                      std::span<const int> lengths) noexcept {
    if (count <= 0 || static_cast<std::size_t>(count) > maximum)
        return false;
    for (const int length : lengths) {
        if (length != count)
            return false;
    }
    return true;
}

template <typename... Numbers> bool allFinite(Numbers... values) noexcept {
    return (std::isfinite(values) && ...);
}

} // namespace daw::jni
