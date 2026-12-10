#include "dsp/m5/TimbralMirrorControl.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

namespace {
using namespace dsp::m5;

TEST(TimbralMirrorControlTest, NamedTargetsAtChestFalsettoAndIntermediateBalance) {
    TimbralMirrorControl control;
    control.setControl(0, 1);
    EXPECT_EQ(control.requestedTargets(), (BandGains{.lowerMidDb = -3.5, .articulationDb = 2}));
    control.setControl(1, 1);
    EXPECT_EQ(control.requestedTargets(), (BandGains{.lowShelfDb = 3, .airDb = 2.5}));
    control.setControl(0.5, 1);
    EXPECT_EQ(control.requestedTargets(), (BandGains{1.5, -1.75, 1.0, 1.25}));
    control.setControl(0.25, 1);
    // smoothstep(0.25) = 5/32.
    EXPECT_EQ(control.requestedTargets(), (BandGains{15.0 / 32, -94.5 / 32, 54.0 / 32, 12.5 / 32}));
    double legacy[4]{};
    control.getTargetGains(legacy);
    EXPECT_EQ(legacy[0], 15.0 / 32);
    EXPECT_EQ(legacy[1], 12.5 / 32);
    EXPECT_EQ(legacy[2], -94.5 / 32);
    EXPECT_EQ(legacy[3], 54.0 / 32);
}

TEST(TimbralMirrorControlTest, StrengthAndConfidenceDerivedActivityScaleTargets) {
    TimbralMirrorControl control(TimbralMirrorControlConfig{.strength01 = 0.5});
    control.setControl(0.5, 1);
    EXPECT_EQ(control.requestedTargets(), (BandGains{0.75, -0.875, 0.5, 0.625}));
    control.setControl(0, 20.0 / 27); // manual upstream activity at confidence 0.7
    EXPECT_NEAR(control.targetLowerMidDb(), -35.0 / 27, 1e-15);
    EXPECT_NEAR(control.targetArticulationDb(), 20.0 / 27, 1e-15);
    control.setStrength(0);
    EXPECT_EQ(control.requestedTargets(), BandGains{});
    control.setStrength(1);
    EXPECT_NEAR(control.targetArticulationDb(), 40.0 / 27, 1e-15);
    control.updateTargets(0, 0);
    EXPECT_EQ(control.effectiveTargets(), BandGains{});
}

TEST(TimbralMirrorControlTest, SanitizesAndClampsConfiguredAndRequestedGains) {
    TimbralMirrorControl control(TimbralMirrorControlConfig{
        .lowShelfMaxDb = 60, .airMaxDb = 50, .lowerMidMaxCutDb = 9, .articulationMaxDb = 6});
    control.setControl(-10, 2);
    EXPECT_EQ(control.effectiveTargets(), (BandGains{.lowerMidDb = -4, .articulationDb = 4}));
    control.setControl(10, 2);
    EXPECT_EQ(control.effectiveTargets(), (BandGains{.lowShelfDb = 4, .airDb = 4}));
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    control.setControl(nan, 1);
    EXPECT_EQ(control.effectiveTargets(), BandGains{});
    control.setControl(1, inf);
    EXPECT_EQ(control.effectiveTargets(), BandGains{});
    control.setTargets(9, -9, nan, inf);
    EXPECT_EQ(control.effectiveTargets(), (BandGains{.lowShelfDb = 4, .airDb = -4}));
    control.setConfig({.strength01 = nan, .lowShelfMaxDb = -5});
    control.setControl(1, 1);
    EXPECT_EQ(control.strength(), 1.0);
    EXPECT_EQ(control.effectiveTargets(), (BandGains{.airDb = 2.5}));
}

TEST(TimbralMirrorControlTest, T95IsMeasuredAtBoundsInBothDirections) {
    for (const auto &[configured, expected] :
         {std::pair{5.0, 15}, {15.0, 15}, {30.0, 30}, {50.0, 30}}) {
        SCOPED_TRACE(configured);
        TimbralMirrorControl control(TimbralMirrorControlConfig{.smoothingMs = configured});
        const int samples = expected * 48;
        EXPECT_NEAR(control.smoothingCoefficient(), std::pow(0.05, 1.0 / samples), 1e-15);
        control.setTargets({.lowShelfDb = 4});
        control.process(samples - 1);
        EXPECT_LT(control.currentLowShelfDb(), 3.8);
        EXPECT_NEAR(control.tick(), 3.8, 1e-12);
        control.setTargets(BandGains{});
        control.process(samples - 1);
        EXPECT_GT(control.currentLowShelfDb(), 0.19);
        EXPECT_NEAR(control.tick(), 0.19, 1e-12);
    }
}

TEST(TimbralMirrorControlTest, DisableKeepsLatestRequestAndRevisionWithdrawsIt) {
    TimbralMirrorControl control(TimbralMirrorControlConfig{.enabled = false});
    control.setTargets({.airDb = 3});
    EXPECT_EQ(control.requestedTargets().airDb, 3);
    EXPECT_EQ(control.effectiveTargets(), BandGains{});
    control.process(720);
    EXPECT_EQ(control.currentGains(), BandGains{});
    control.setEnabled(true);
    control.process(720);
    EXPECT_NEAR(control.currentAirDb(), 2.85, 1e-12);
    control.setEnabled(false);
    control.setTargets({.airDb = -2.5});
    control.process(720);
    EXPECT_NEAR(control.currentAirDb(), 0.1425, 1e-12);
    control.setEnabled(true);
    EXPECT_EQ(control.targetAirDb(), -2.5);
    control.setRevision(9);
    EXPECT_EQ(control.requestedTargets(), BandGains{});
    EXPECT_FALSE(control.hasRequest());
    control.reset();
    EXPECT_EQ(control.currentGains(), BandGains{});
    EXPECT_EQ(control.revision(), 9u);
}

TEST(TimbralMirrorControlTest, SampleIndexedRequestsMatchClosedFormWithinEveryEvent) {
    TimbralMirrorControl control;
    const double coefficient = std::pow(0.05, 1.0 / 720);
    double start = 0;
    for (const auto &[target, samples] :
         {std::pair{4.0, 31}, {-2.5, 512}, {1.0, 155}, {0.0, 731}}) {
        control.setTargets({.articulationDb = target});
        for (int n = 1; n <= samples; ++n) {
            control.tick();
            EXPECT_NEAR(control.currentArticulationDb(),
                        target + (start - target) * std::pow(coefficient, n), 1e-12)
                << "target " << target << ", sample " << n;
            EXPECT_EQ(control.currentAirDb(), 0);
        }
        start = target + (start - target) * std::pow(coefficient, samples);
    }
}
} // namespace
