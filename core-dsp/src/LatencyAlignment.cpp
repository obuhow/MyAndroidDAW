#include "dsp/LatencyAlignment.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace dsp {
namespace {
constexpr auto kMaxTimestampAge = 250'000'000;
constexpr double kNanosPerSecond = 1'000'000'000.0;
} // namespace

bool timestampFresh(StreamTimestamp stamp, std::int64_t nowNanos) noexcept {
    return stamp.rate > 0 && stamp.frame >= 0 && stamp.nanos > 0 && nowNanos >= stamp.nanos &&
           nowNanos - stamp.nanos <= kMaxTimestampAge;
}

bool timestampContinuous(std::optional<StreamTimestamp> previous,
                         StreamTimestamp current) noexcept {
    if (current.frame < 0 || current.nanos <= 0 || current.rate <= 0)
        return false;
    if (!previous)
        return true;
    if (previous->frame < 0 || previous->nanos <= 0 || previous->rate != current.rate ||
        current.frame < previous->frame || current.nanos < previous->nanos)
        return false;
    const double seconds = static_cast<double>(current.nanos - previous->nanos) / kNanosPerSecond;
    const double frames = static_cast<double>(current.frame - previous->frame);
    if (seconds == 0.0)
        return frames == 0.0;
    // Allow timestamp jitter and small independent hardware clock drift.
    return std::abs(frames - seconds * current.rate) <= (0.002 + seconds * 0.002) * current.rate;
}

std::optional<std::int64_t> captureOffset(CaptureAnchor capture, PlaybackAnchor playback,
                                          StreamTimestamp input, StreamTimestamp output,
                                          std::int32_t projectRate,
                                          std::int64_t nowNanos) noexcept {
    if (!timestampFresh(input, nowNanos) || !timestampFresh(output, nowNanos) ||
        capture.streamFrame < 0 || playback.streamFrame < 0 || playback.projectFrame < 0 ||
        capture.fallbackProjectFrame < 0 || projectRate <= 0 ||
        capture.generation != playback.generation) {
        return std::nullopt;
    }
    const double captureToOutputSeconds =
        static_cast<double>(input.nanos - output.nanos) / kNanosPerSecond +
        static_cast<double>(capture.streamFrame - input.frame) / input.rate +
        static_cast<double>(output.frame - playback.streamFrame) / output.rate;
    const double offset =
        static_cast<double>(capture.fallbackProjectFrame - playback.projectFrame) -
        captureToOutputSeconds * projectRate;
    // The callback-relative correction must be local. This also bounds rounding
    // and rejects clocks with unrelated frame origins.
    if (std::abs(offset) > projectRate) {
        return std::nullopt;
    }
    return std::llround(offset);
}

std::int64_t placeCapture(std::int64_t fallback, std::int64_t automatic,
                          std::int64_t manual) noexcept {
    const auto subtract = [](std::int64_t frame, std::int64_t offset) {
        constexpr auto min = std::numeric_limits<std::int64_t>::min();
        constexpr auto max = std::numeric_limits<std::int64_t>::max();
        if (offset > 0 && frame < min + offset)
            return min;
        if (offset < 0 && frame > max + offset)
            return max;
        return frame - offset;
    };
    if ((automatic < 0) != (manual < 0)) {
        return std::max<std::int64_t>(0, subtract(fallback, automatic + manual));
    }
    return std::max<std::int64_t>(0, subtract(subtract(fallback, automatic), manual));
}
} // namespace dsp
