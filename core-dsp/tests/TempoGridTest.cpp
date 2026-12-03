#include "dsp/TempoGrid.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

#include <gtest/gtest.h>

namespace {

void expectPosition(const dsp::BarBeatTick &actual, std::int64_t bar, std::int32_t beat,
                    std::int32_t tick) {
    EXPECT_EQ(actual.bar, bar);
    EXPECT_EQ(actual.beat, beat);
    EXPECT_EQ(actual.tick, tick);
}

TEST(TempoGridTest, DefaultsAndFrameDurationsFollowTempoAndTimeSignature) {
    struct TestCase {
        double sampleRate;
        double bpm;
        dsp::TimeSignature signature;
    };

    constexpr std::array<double, 2> sampleRates{48000.0, 44100.0};
    constexpr std::array<double, 4> bpms{60.0, 120.0, 128.5, 174.0};
    constexpr std::array<dsp::TimeSignature, 3> signatures{
        dsp::TimeSignature{4, 4}, dsp::TimeSignature{3, 4}, dsp::TimeSignature{6, 8}};

    for (const double sampleRate : sampleRates) {
        for (const double bpm : bpms) {
            for (const auto signature : signatures) {
                const TestCase testCase{sampleRate, bpm, signature};
                const dsp::TempoGrid grid(testCase.sampleRate, testCase.bpm, testCase.signature);
                const double expectedBeat =
                    (testCase.sampleRate * 60.0 / testCase.bpm) *
                    (4.0 / static_cast<double>(testCase.signature.denominator));
                EXPECT_NEAR(grid.framesPerBeat(), expectedBeat, 1e-9);
                EXPECT_NEAR(grid.framesPerBar(),
                            expectedBeat * static_cast<double>(testCase.signature.numerator), 1e-9);
            }
        }
    }

    const dsp::TempoGrid defaults;
    EXPECT_DOUBLE_EQ(defaults.sampleRate(), 48000.0);
    EXPECT_DOUBLE_EQ(defaults.bpm(), dsp::kDefaultBpm);
    EXPECT_EQ(defaults.timeSignature().numerator, 4U);
    EXPECT_EQ(defaults.timeSignature().denominator, 4U);
}

TEST(TempoGridTest, ClampsBpmAndTimeSignature) {
    dsp::TempoGrid grid(48000.0, 1.0, {0, 3});
    EXPECT_DOUBLE_EQ(grid.bpm(), dsp::kMinBpm);
    EXPECT_EQ(grid.timeSignature().numerator, 1U);
    EXPECT_EQ(grid.timeSignature().denominator, 4U);

    grid.setBpm(1000.0);
    grid.setTimeSignature({17, 32});
    EXPECT_DOUBLE_EQ(grid.bpm(), dsp::kMaxBpm);
    EXPECT_EQ(grid.timeSignature().numerator, 16U);
    EXPECT_EQ(grid.timeSignature().denominator, 4U);

    grid.setBpm(std::numeric_limits<double>::quiet_NaN());
    EXPECT_DOUBLE_EQ(grid.bpm(), dsp::kDefaultBpm);
    grid.setBpm(std::numeric_limits<double>::infinity());
    EXPECT_DOUBLE_EQ(grid.bpm(), dsp::kMaxBpm);
    grid.setBpm(-std::numeric_limits<double>::infinity());
    EXPECT_DOUBLE_EQ(grid.bpm(), dsp::kMinBpm);

    for (const std::uint32_t denominator : {1U, 2U, 4U, 8U, 16U}) {
        grid.setTimeSignature({7, denominator});
        EXPECT_EQ(grid.timeSignature().numerator, 7U);
        EXPECT_EQ(grid.timeSignature().denominator, denominator);
    }
}

TEST(TempoGridTest, SupportsWholeNoteTimeSignature) {
    dsp::TempoGrid grid(48000.0, 120.0, {1, 1});
    EXPECT_EQ(grid.timeSignature().numerator, 1U);
    EXPECT_EQ(grid.timeSignature().denominator, 1U);

    // A 1/1 beat is a whole note: four quarter notes long.
    EXPECT_NEAR(grid.framesPerBeat(), 96'000.0, 1e-9);
    EXPECT_NEAR(grid.framesPerBar(), 96'000.0, 1e-9);

    expectPosition(grid.frameToBarBeatTick(0), 1, 1, 0);
    expectPosition(grid.frameToBarBeatTick(47'999), 1, 1, 480);
    expectPosition(grid.frameToBarBeatTick(96'000), 2, 1, 0);

    EXPECT_EQ(grid.barBeatTickToFrame({1, 1, 0}), 0);
    EXPECT_EQ(grid.barBeatTickToFrame({2, 1, 0}), 96'000);

    grid.setTimeSignature({4, 1});
    EXPECT_EQ(grid.timeSignature().denominator, 1U);
    EXPECT_NEAR(grid.framesPerBar(), 4.0 * 96'000.0, 1e-9);
    expectPosition(grid.frameToBarBeatTick(96'000), 1, 2, 0);
    expectPosition(grid.frameToBarBeatTick(384'000), 2, 1, 0);
}

TEST(TempoGridTest, SetSampleRateUpdatesDurationsAndRejectsInvalidValues) {
    dsp::TempoGrid grid;
    grid.setSampleRate(44100.0);
    EXPECT_DOUBLE_EQ(grid.sampleRate(), 44100.0);
    EXPECT_DOUBLE_EQ(grid.framesPerBeat(), 22050.0);

    grid.setSampleRate(0.0);
    EXPECT_DOUBLE_EQ(grid.sampleRate(), 48000.0);
    grid.setSampleRate(std::numeric_limits<double>::quiet_NaN());
    EXPECT_DOUBLE_EQ(grid.sampleRate(), 48000.0);
}

TEST(TempoGridTest, ConvertsFrameZeroNegativeFramesAndBeatBoundaries) {
    const dsp::TempoGrid grid(48000.0, 120.0, {4, 4});

    expectPosition(grid.frameToBarBeatTick(-1), 1, 1, 0);
    expectPosition(grid.frameToBarBeatTick(0), 1, 1, 0);
    expectPosition(grid.frameToBarBeatTick(24'000), 1, 2, 0);
    expectPosition(grid.frameToBarBeatTick(48'000), 1, 3, 0);
    expectPosition(grid.frameToBarBeatTick(72'000), 1, 4, 0);
    expectPosition(grid.frameToBarBeatTick(96'000), 2, 1, 0);
    expectPosition(grid.frameToBarBeatTick(192'000), 3, 1, 0);

    EXPECT_EQ(grid.barBeatTickToFrame({0, 1, 0}), 0);
    EXPECT_EQ(grid.barBeatTickToFrame({1, 0, 0}), 0);
    EXPECT_EQ(grid.barBeatTickToFrame({1, 1, 0}), 0);
    EXPECT_EQ(grid.barBeatTickToFrame({1, 2, 0}), 24'000);
    EXPECT_EQ(grid.barBeatTickToFrame({2, 1, 0}), 96'000);
}

TEST(TempoGridTest, BarBeatTickRoundTripCoversBarsBeatsAndTicks) {
    constexpr std::array<dsp::TimeSignature, 4> signatures{
        dsp::TimeSignature{4, 4}, dsp::TimeSignature{3, 4}, dsp::TimeSignature{6, 8},
        dsp::TimeSignature{1, 1}};
    constexpr std::array<std::int32_t, 5> ticks{0, 1, 239, 480, 959};

    for (const double sampleRate : {48000.0, 44100.0}) {
        for (const auto signature : signatures) {
            const dsp::TempoGrid grid(sampleRate, 128.5, signature);
            for (std::int64_t bar = 1; bar <= 3; ++bar) {
                for (std::uint32_t beat = 1; beat <= signature.numerator; ++beat) {
                    for (const std::int32_t tick : ticks) {
                        const dsp::BarBeatTick expected{bar, static_cast<std::int32_t>(beat), tick};
                        const std::int64_t frame = grid.barBeatTickToFrame(expected);
                        const dsp::BarBeatTick actual = grid.frameToBarBeatTick(frame);
                        EXPECT_EQ(actual.bar, expected.bar) << "frame=" << frame;
                        EXPECT_EQ(actual.beat, expected.beat) << "frame=" << frame;
                        EXPECT_EQ(actual.tick, expected.tick) << "frame=" << frame;
                    }
                }
            }
        }
    }
}

TEST(TempoGridTest, FrameRoundTripWorksAtTickResolution) {
    const dsp::TempoGrid grid(48000.0, 120.0, {4, 4});
    constexpr std::array<std::int64_t, 12> frames{0,      25,     50,     23'975, 24'000, 24'025,
                                                  47'975, 48'000, 95'975, 96'000, 96'025, 191'975};

    for (const std::int64_t frame : frames) {
        EXPECT_EQ(grid.barBeatTickToFrame(grid.frameToBarBeatTick(frame)), frame);
    }
}

TEST(TempoGridTest, ClampsInvalidTicksAndNormalizesBeatsBeyondBar) {
    const dsp::TempoGrid grid(48000.0, 120.0, {4, 4});
    EXPECT_EQ(grid.barBeatTickToFrame({1, 1, -10}), 0);
    EXPECT_EQ(grid.barBeatTickToFrame({1, 1, 1000}),
              grid.barBeatTickToFrame({1, 1, dsp::kTicksPerBeat - 1}));
    EXPECT_EQ(grid.barBeatTickToFrame({1, 5, 0}), 96'000);
}

TEST(TempoGridTest, SnapsToEverySupportedDivision) {
    struct SnapCase {
        std::int64_t frame;
        dsp::SnapDivision division;
        std::int64_t expected;
    };

    const dsp::TempoGrid grid(48000.0, 120.0, {4, 4});
    constexpr std::array<SnapCase, 12> cases{
        SnapCase{47'999, dsp::SnapDivision::Bar, 0},
        SnapCase{50'000, dsp::SnapDivision::Bar, 96'000},
        SnapCase{96'000, dsp::SnapDivision::Bar, 96'000},
        SnapCase{11'999, dsp::SnapDivision::Beat, 0},
        SnapCase{13'000, dsp::SnapDivision::Beat, 24'000},
        SnapCase{24'000, dsp::SnapDivision::Beat, 24'000},
        SnapCase{5'000, dsp::SnapDivision::HalfBeat, 0},
        SnapCase{7'000, dsp::SnapDivision::HalfBeat, 12'000},
        SnapCase{18'000, dsp::SnapDivision::HalfBeat, 24'000},
        SnapCase{2'000, dsp::SnapDivision::QuarterBeat, 0},
        SnapCase{4'000, dsp::SnapDivision::QuarterBeat, 6'000},
        SnapCase{21'000, dsp::SnapDivision::QuarterBeat, 24'000},
    };

    for (const auto &testCase : cases) {
        EXPECT_EQ(grid.snapFrame(testCase.frame, testCase.division), testCase.expected);
    }
    for (const auto division : {dsp::SnapDivision::Bar, dsp::SnapDivision::Beat,
                                dsp::SnapDivision::HalfBeat, dsp::SnapDivision::QuarterBeat}) {
        EXPECT_EQ(grid.snapFrame(-100, division), 0);
        EXPECT_EQ(grid.snapFrame(0, division), 0);
    }
}

TEST(TempoGridTest, PublicApiIsNoexcept) {
    dsp::TempoGrid grid;
    static_assert(noexcept(grid.setSampleRate(48000.0)));
    static_assert(noexcept(grid.setBpm(120.0)));
    static_assert(noexcept(grid.setTimeSignature({4, 4})));
    static_assert(noexcept(grid.framesPerBeat()));
    static_assert(noexcept(grid.framesPerBar()));
    static_assert(noexcept(grid.frameToBarBeatTick(0)));
    static_assert(noexcept(grid.barBeatTickToFrame({})));
    static_assert(noexcept(grid.snapFrame(0, dsp::SnapDivision::Beat)));
    SUCCEED();
}

} // namespace
