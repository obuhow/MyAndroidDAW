#include "dsp/m5/RegisterEstimator.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
using namespace dsp::m5;
using Mode = RegisterEstimator::Mode;
using Label = RegisterEstimator::Result::Label;

constexpr auto kFlags =
    ModulationFrame::ValidPitch | ModulationFrame::ValidSpectral | ModulationFrame::ValidHnr;
constexpr std::array kChest{0.0, -1.0, -2.0, 2.0};
constexpr std::array kFalsetto{0.0, 1.0, -0.5, 0.0};

VoiceProfile profile(VoiceProfileIdentity identity, std::array<double, 4> mean) {
    VoiceProfile result;
    result.identity = identity;
    result.calibrated = result.present = true;
    result.eligibleFrameCount = result.totalFrameCount = 100;
    result.mu = mean;
    result.sigma = {0.25, 0.35, 0.3, 0.4};
    return result;
}

class RegisterEstimatorTest : public testing::Test {
  protected:
    VoiceProfile chest = profile(VoiceProfileIdentity::Chest, kChest);
    VoiceProfile falsetto = profile(VoiceProfileIdentity::Falsetto, kFalsetto);
    RegisterEstimator estimator{chest, falsetto};
};

double distance(const std::array<double, 4> &x, const VoiceProfile &p) {
    constexpr double weights[] = {0.15, 0.35, 0.25, 0.25};
    double result = 0.0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double z = std::min(8.0, std::abs(x[i] - p.mu[i]) / p.sigma[i]);
        result += weights[i] * z * z;
    }
    return result;
}

void expectNeutral(const RegisterEstimator::Result &r) {
    EXPECT_FALSE(r.valid);
    EXPECT_TRUE(r.neutral);
    EXPECT_EQ(r.balance, 0.5);
    EXPECT_EQ(r.confidence, 0.0);
    EXPECT_EQ(r.activity, 0.0);
    EXPECT_EQ(r.label, Label::Unknown);
}

TEST_F(RegisterEstimatorTest, ChestAndFalsettoAtIdenticalF0MatchIndependentDistances) {
    for (const auto &spectrum : {kChest, kFalsetto}) {
        constexpr double pitchConfidence = 0.69;
        const std::array x{0.0, spectrum[1] + 0.07, spectrum[2], spectrum[3]};
        const double dc = distance(x, chest), df = distance(x, falsetto);
        const double balance = 0.5 + 0.5 * std::tanh((dc - df) / 4.0);
        const double confidence =
            pitchConfidence * std::exp(-0.5 * std::min(dc, df)) * std::abs(2 * balance - 1);
        const double t = (confidence - 0.5) / 0.3;
        const auto r = estimator.estimate(220.0, 1000 * std::exp2(x[1]), std::pow(10.0, x[2]),
                                          10 * x[3], pitchConfidence, true, kFlags);
        ASSERT_TRUE(r.valid);
        EXPECT_FALSE(r.neutral);
        EXPECT_NEAR(r.balance, balance, 1e-13);
        EXPECT_NEAR(r.confidence, confidence, 1e-13);
        EXPECT_NEAR(r.activity, 3 * t * t - 2 * t * t * t, 1e-13);
        EXPECT_EQ(r.balance > 0.5, spectrum == kFalsetto);
    }
}

TEST_F(RegisterEstimatorTest, NearbyF0ChangesDoNotOverrideSpectralRegister) {
    for (double f0 : {185.0, 220.0, 260.0}) {
        auto r = estimator.estimate(f0, 2000, std::sqrt(0.1), 0, 0.9, true, kFlags);
        ASSERT_TRUE(r.valid) << f0;
        EXPECT_GT(r.balance, 0.99);
    }
    expectNeutral(estimator.estimate(110.0, 2000, std::sqrt(0.1), 0, 0.9, true, kFlags));
}

TEST_F(RegisterEstimatorTest, AmbiguousOutOfDistributionAndMissingProfilesAreNeutral) {
    const std::array midpoint{0.0, 0.0, -1.25, 1.0};
    expectNeutral(estimator.estimate(midpoint, 1.0, true, kFlags));
    expectNeutral(estimator.estimate(std::array{8.0, 8.0, -8.0, -8.0}, 1.0, true, kFlags));
    for (int i = 0; i <= 100; ++i) {
        std::array<double, 4> x{};
        for (std::size_t j = 0; j < x.size(); ++j)
            x[j] = std::lerp(kChest[j], kFalsetto[j], i / 100.0);
        const auto result = estimator.estimate(x, 1.0, true, kFlags);
        if (result.balance > 0.35 && result.balance < 0.65)
            expectNeutral(result);
    }
    RegisterEstimator missing;
    missing.setChestProfile(chest);
    expectNeutral(missing.estimate(kChest, 1.0, true, kFlags));
}

TEST_F(RegisterEstimatorTest, ManualModesPreserveExactBalanceAndConfidenceActivityCurve) {
    RegisterEstimator noProfiles;
    for (const auto mode : {Mode::ManualChest, Mode::ManualFalsetto}) {
        for (double confidence : {0.6, 0.7, 0.8, 1.0}) {
            const auto r = noProfiles.estimate(kChest, confidence, true, kFlags, mode);
            const double t = std::min(1.0, (confidence - 0.5) / 0.3);
            ASSERT_TRUE(r.valid);
            EXPECT_DOUBLE_EQ(r.balance, mode == Mode::ManualChest ? 0.0 : 1.0);
            EXPECT_EQ(r.confidence, confidence);
            EXPECT_NEAR(r.activity, 3 * t * t - 2 * t * t * t, 1e-14);
        }
        expectNeutral(noProfiles.estimate(kChest, std::nextafter(0.5f, 0.0f), true, kFlags, mode));
        const auto at = noProfiles.estimate(kChest, 0.5f, true, kFlags, mode);
        EXPECT_TRUE(at.valid);
        EXPECT_TRUE(at.neutral);
        EXPECT_EQ(at.activity, 0.0);
        EXPECT_EQ(at.balance, 0.5);
    }
}

TEST_F(RegisterEstimatorTest, UnspecifiedManualNeverClassifiesAndClearsPriorAutoEvidence) {
    for (const auto mode : {Mode::ManualUnspecified, static_cast<Mode>(255)}) {
        estimator.reset();
        EXPECT_EQ(estimator.estimate(kChest, 0.9, true, kFlags, Mode::Auto, 0).label,
                  Label::Unknown);
        EXPECT_EQ(estimator.estimate(kChest, 0.9, true, kFlags, Mode::Auto, 7200).label,
                  Label::Chest);
        expectNeutral(estimator.estimate(kChest, 0.9, true, kFlags, mode, 7201));
        EXPECT_EQ(estimator.estimate(kChest, 0.9, true, kFlags, Mode::Auto, 7202).label,
                  Label::Unknown);
        EXPECT_EQ(estimator.estimate(kChest, 0.9, true, kFlags, Mode::Auto, 14401).label,
                  Label::Unknown);
        EXPECT_EQ(estimator.estimate(kChest, 0.9, true, kFlags, Mode::Auto, 14402).label,
                  Label::Chest);
    }
}

TEST_F(RegisterEstimatorTest, InvalidFlagsVoicingAndNonFiniteAutoInputsAreRejected) {
    for (auto missing :
         {ModulationFrame::ValidPitch, ModulationFrame::ValidSpectral, ModulationFrame::ValidHnr}) {
        expectNeutral(estimator.estimate(kChest, 0.9, true, kFlags & ~missing));
    }
    expectNeutral(estimator.estimate(kChest, 0.9, false, kFlags));
    expectNeutral(estimator.estimate(kChest, std::nextafter(0.5f, 0.0f), true, kFlags));
    for (const double bad :
         {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        for (std::size_t i = 0; i < kChest.size(); ++i) {
            auto x = kChest;
            x[i] = bad;
            expectNeutral(estimator.estimate(x, 0.9, true, kFlags));
        }
        expectNeutral(estimator.estimate(bad, 500, 0.01, 20, 0.9, true, kFlags));
        expectNeutral(estimator.estimate(kChest, bad, true, kFlags, Mode::ManualChest));
    }
}

TEST_F(RegisterEstimatorTest, MalformedRawAutoFeaturesCannotBecomeAValidZeroVector) {
    const auto zero = profile(VoiceProfileIdentity::Chest, {0, 0, 0, 0});
    RegisterEstimator subject{zero, falsetto};
    const std::array<double, 4> good{220, 1000, 1, 0};
    ASSERT_TRUE(subject.estimate(220, 1000, 1, 0, .9, true, kFlags).valid);
    for (std::size_t field = 0; field < good.size(); ++field) {
        for (const double bad :
             {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
              -std::numeric_limits<double>::infinity()}) {
            SCOPED_TRACE(field);
            auto raw = good;
            raw[field] = bad;
            expectNeutral(subject.estimate(raw[0], raw[1], raw[2], raw[3], .9, true, kFlags));
        }
    }
    for (const auto raw :
         {std::array{0.0, 1000.0, 1.0, 0.0}, std::array{-1.0, 1000.0, 1.0, 0.0},
          std::array{220.0, 0.0, 1.0, 0.0}, std::array{220.0, -1.0, 1.0, 0.0},
          std::array{220.0, 1000.0, -0.01, 0.0}, std::array{220.0, 1000.0, 1.01, 0.0}}) {
        expectNeutral(subject.estimate(raw[0], raw[1], raw[2], raw[3], .9, true, kFlags));
    }
}

TEST_F(RegisterEstimatorTest, MalformedFrameClearsAutoDwellWithoutChangingRevision) {
    const auto zero = profile(VoiceProfileIdentity::Chest, {0, 0, 0, 0});
    RegisterEstimator subject{zero, falsetto};
    ModulationFrame f;
    f.freqHz = 220;
    f.spectralCentroidHz = 1000;
    f.spectralFlatness = 1;
    f.hnrDb = 0;
    f.pitchConfidence = .9f;
    f.validFlags = kFlags;
    f.voiced = true;
    f.revision = 7;
    EXPECT_EQ(subject.estimate(f, Mode::Auto, 0).label, Label::Unknown);
    f.spectralCentroidHz = 0;
    expectNeutral(subject.estimate(f, Mode::Auto, 7199));
    f.spectralCentroidHz = 1000;
    EXPECT_EQ(subject.estimate(f, Mode::Auto, 7200).label, Label::Unknown);
    EXPECT_EQ(subject.estimate(f, Mode::Auto, 14399).label, Label::Unknown);
    EXPECT_EQ(subject.estimate(f, Mode::Auto, 14400).label, Label::Chest);
}

TEST_F(RegisterEstimatorTest, HysteresisSwitchesAtExactProjectSampleForBothRegisters) {
    for (auto [sampleRate, window] : {std::pair{48000.0, 7200}, {44100.0, 6615}}) {
        estimator.reset();
        estimator.setSampleRate(sampleRate);
        const auto at = [&](const auto &x, int n) {
            return estimator.estimate(x, 0.9, true, kFlags, Mode::Auto, n);
        };
        const auto first = at(kChest, 100);
        EXPECT_LT(first.balance, 0.001);
        EXPECT_EQ(first.label, Label::Unknown);
        EXPECT_EQ(at(kChest, 100 + window - 1).label, Label::Unknown);
        EXPECT_EQ(at(kChest, 100 + window).label, Label::Chest);
        const int switchAt = 100 + window + 1;
        const auto moved = at(kFalsetto, switchAt);
        EXPECT_GT(moved.balance, 0.999);
        EXPECT_EQ(moved.label, Label::Chest);
        EXPECT_EQ(at(kFalsetto, switchAt + window - 1).label, Label::Chest);
        EXPECT_EQ(at(kFalsetto, switchAt + window).label, Label::Falsetto);
    }
}

TEST_F(RegisterEstimatorTest, InvalidFrameRevisionAndResetClearPendingAndLockedLabels) {
    ModulationFrame f;
    f.freqHz = 220;
    f.spectralCentroidHz = 500;
    f.spectralFlatness = 0.01f;
    f.hnrDb = 20;
    f.pitchConfidence = 0.9f;
    f.voiced = true;
    f.validFlags = kFlags;
    f.revision = 7;
    const auto at = [&](int n) { return estimator.estimate(f, Mode::Auto, n); };
    EXPECT_EQ(at(0).label, Label::Unknown);
    EXPECT_EQ(at(7200).label, Label::Chest);
    f.voiced = false;
    expectNeutral(at(7201));
    f.voiced = true;
    EXPECT_EQ(at(7202).label, Label::Unknown);
    f.revision = 8;
    expectNeutral(at(14402));
    EXPECT_EQ(at(14403).label, Label::Unknown);
    EXPECT_EQ(at(21602).label, Label::Unknown);
    EXPECT_EQ(at(21603).label, Label::Chest);
    estimator.reset();
    EXPECT_EQ(at(21604).label, Label::Unknown);
}
} // namespace
