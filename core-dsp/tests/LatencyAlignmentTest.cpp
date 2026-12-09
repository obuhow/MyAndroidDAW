#include "dsp/LatencyAlignment.h"

#include <gtest/gtest.h>

#include <limits>

namespace {
TEST(LatencyAlignment, MapsCaptureToAudibleProjectPosition) {
    for (const auto rate : {44100, 48000, 96000}) {
        for (const auto block : {96, 256, 512}) {
            // Independent timeline: output frame 0 is heard at 1s, input
            // frame 0 is captured at 1.02s; the project starts at frame 10000.
            const dsp::StreamTimestamp input{rate / 10, 1'120'000'000, rate};
            const dsp::StreamTimestamp output{rate / 10, 1'100'000'000, rate};
            const auto expected = 10000 + rate / 50 + block;
            const dsp::CaptureAnchor capture{block, expected + rate / 25, 7};
            const dsp::PlaybackAnchor playback{block * 2, 10000 + block * 2, 7};
            const auto offset =
                dsp::captureOffset(capture, playback, input, output, rate, 1'130'000'000);
            ASSERT_EQ(offset, rate / 25);
            for (const auto manual : {-rate / 100, 0, rate / 100}) {
                EXPECT_EQ(dsp::placeCapture(capture.fallbackProjectFrame, *offset, manual),
                          expected - manual);
            }
        }
    }
}

TEST(LatencyAlignment, RejectsMissingStaleOrContradictoryClocks) {
    const dsp::StreamTimestamp stamp{480, 1'010'000'000, 48000};
    const dsp::CaptureAnchor capture{480, 480, 1};
    const dsp::PlaybackAnchor playback{0, 0, 1};
    EXPECT_EQ(dsp::captureOffset(capture, playback, stamp, stamp, 48000, stamp.nanos), 0);
    EXPECT_FALSE(dsp::captureOffset(capture, playback, {}, stamp, 48000, stamp.nanos));
    EXPECT_FALSE(dsp::captureOffset(capture, playback, stamp, {}, 48000, stamp.nanos));
    EXPECT_FALSE(dsp::captureOffset(capture, playback, stamp, stamp, 48000, 1'300'000'000));
    EXPECT_FALSE(dsp::captureOffset(capture, {0, 0, 2}, stamp, stamp, 48000, stamp.nanos));
    EXPECT_FALSE(dsp::captureOffset(capture, {96000, 0, 1}, stamp, stamp, 48000, stamp.nanos));
}

TEST(LatencyAlignment, ManualFallbackClampsAtTimelineBoundaries) {
    EXPECT_EQ(dsp::placeCapture(5, 0, 10), 0);
    EXPECT_EQ(dsp::placeCapture(0, 0, -10), 10);
    constexpr auto max = std::numeric_limits<std::int64_t>::max();
    constexpr auto min = std::numeric_limits<std::int64_t>::min();
    EXPECT_EQ(dsp::placeCapture(max, min, max), max);
    EXPECT_EQ(dsp::placeCapture(max, min, 0), max);
    EXPECT_EQ(dsp::placeCapture(max, max, max), 0);
}

TEST(LatencyAlignment, SeparateStreamRatesAndLongTermDrift) {
    const dsp::StreamTimestamp input{4410, 1'100'000'000, 44100};
    const dsp::StreamTimestamp output{9600, 1'100'000'000, 96000};
    // 10ms after input origin = 960 output frames = 480 project frames.
    EXPECT_EQ(dsp::captureOffset({441, 508, 1}, {0, 0, 1}, input, output, 48000, 1'110'000'000),
              28);
    // At 100 ppm a nominal-rate mapping extrapolated over 30 s would
    // accumulate 144 project frames. A discontinuity is much larger.
    const dsp::StreamTimestamp start{0, 1'000'000'000, 48000};
    EXPECT_TRUE(dsp::timestampContinuous(start, {1'440'144, 31'000'000'000, 48000}));
    EXPECT_FALSE(dsp::timestampContinuous(start, {1'450'000, 31'000'000'000, 48000}));
    EXPECT_FALSE(dsp::timestampContinuous(input, {4300, 1'110'000'000, 44100}));
}
} // namespace
