#pragma once

#include <cstdint>
#include <optional>

namespace dsp {

struct StreamTimestamp {
    std::int64_t frame;
    std::int64_t nanos;
    std::int32_t rate;
};

struct CaptureAnchor {
    std::int64_t streamFrame;
    std::int64_t fallbackProjectFrame;
    std::uint64_t generation;
};

struct PlaybackAnchor {
    std::int64_t streamFrame;
    std::int64_t projectFrame;
    std::uint64_t generation;
};

[[nodiscard]] bool timestampFresh(StreamTimestamp stamp, std::int64_t nowNanos) noexcept;
[[nodiscard]] bool timestampContinuous(std::optional<StreamTimestamp> previous,
                                       StreamTimestamp current) noexcept;

// Signed automatic offset relative to the capture anchor's uncorrected project position.
[[nodiscard]] std::optional<std::int64_t>
captureOffset(CaptureAnchor capture, PlaybackAnchor playback, StreamTimestamp input,
              StreamTimestamp output, std::int32_t projectRate, std::int64_t nowNanos) noexcept;

[[nodiscard]] std::int64_t placeCapture(std::int64_t fallback, std::int64_t automatic,
                                        std::int64_t manual) noexcept;

} // namespace dsp
