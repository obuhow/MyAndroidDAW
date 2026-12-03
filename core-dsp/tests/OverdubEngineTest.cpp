#include "dsp/OverdubEngine.h"

#include <gtest/gtest.h>

TEST(OverdubEngineTest, TotalOffsetFramesFormula) {
    dsp::LatencyState state{};
    state.autoOffsetFrames = 1200;
    state.autoAvailable = true;
    state.autoEnabled = true;
    state.manualOffsetMs = 2.5f;
    state.sampleRate = 48000;
    EXPECT_EQ(state.manualOffsetFrames(), 120LL);
    EXPECT_EQ(state.totalOffsetFrames(), 1320LL);
}

TEST(OverdubEngineTest, ManualOffsetAlwaysContributesWhenAutoUnavailable) {
    dsp::LatencyState state{};
    state.autoOffsetFrames = 1200;
    state.autoAvailable = false;
    state.autoEnabled = true;
    state.manualOffsetMs = -1.0f;
    state.sampleRate = 48000;
    EXPECT_EQ(state.totalOffsetFrames(), -48LL);
}

TEST(OverdubEngineTest, AutoDisabledExcludesAutomaticOffset) {
    dsp::LatencyState state{};
    state.autoOffsetFrames = 1200;
    state.autoAvailable = true;
    state.autoEnabled = false;
    state.manualOffsetMs = 0.0f;
    state.sampleRate = 48000;
    EXPECT_EQ(state.totalOffsetFrames(), 0LL);
}

TEST(OverdubEngineTest, ComputeClipStartFrameSubtractsTotalOffset) {
    dsp::OverdubEngine engine;
    dsp::LatencyState state{};
    state.autoOffsetFrames = 100;
    state.autoAvailable = true;
    state.autoEnabled = true;
    state.manualOffsetMs = 1.0f;
    state.sampleRate = 48000;
    engine.updateLatencyState(state);
    EXPECT_EQ(engine.computeClipStartFrame(10000), 10000LL - 148LL);
}
