#include "dsp/m5/VoiceProfile.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
using namespace dsp::m5;

std::vector<ModulationFrame> frames(std::size_t count = 100, int hop = 512) {
    std::vector<ModulationFrame> result(count);
    for (std::size_t i = 0; i < count; ++i) {
        auto &f = result[i];
        f.frameIndex = 2048 + static_cast<std::int64_t>(i) * hop;
        f.freqHz = 110.0f;
        f.spectralCentroidHz = 2000.0f;
        f.spectralFlatness = 0.01f;
        f.hnrDb = 15.0f;
        f.pitchConfidence = 0.9f;
        f.voiced = true;
        f.validFlags = ModulationFrame::ValidPitch | ModulationFrame::ValidSpectral |
                       ModulationFrame::ValidHnr;
    }
    return result;
}

VoiceProfileCalibrationResult calibrate(const std::vector<ModulationFrame> &input,
                                        const VoiceAnalysis *analysis = nullptr) {
    return VoiceProfile::calibrate(input, 48000, VoiceProfileIdentity::Chest, analysis);
}

TEST(VoiceProfileTest, TransformsFeaturesAndAppliesAllFourScaleFloors) {
    auto input = frames();
    const auto result = calibrate(input);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_STREQ(result.profile.displayName.data(), "Chest");
    EXPECT_EQ(result.profile.mu[0], -1.0);
    EXPECT_EQ(result.profile.mu[1], 1.0);
    EXPECT_NEAR(result.profile.mu[2], -2.0, 1e-7);
    EXPECT_EQ(result.profile.mu[3], 1.5);
    EXPECT_EQ(result.profile.sigma, (std::array{0.25, 0.25, 0.25, 0.30}));
    EXPECT_EQ(result.diagnostics.eligibleFrames, 100u);
    EXPECT_EQ(result.diagnostics.totalFrames, 100u);
    EXPECT_EQ(result.diagnostics.rejectedFrames, 0u);
    for (const auto &[flatness, expected] : {std::pair{0.0f, -8.0}, {1.0f, 0.0}}) {
        for (auto &f : input)
            f.spectralFlatness = flatness;
        auto edge = calibrate(input);
        ASSERT_TRUE(edge.ok);
        EXPECT_NEAR(edge.profile.mu[2], expected, 1e-6);
    }
}

TEST(VoiceProfileTest, EvenSizedMedianAndMadIgnoreAnExtremeOutlier) {
    auto input = frames();
    for (int i = 0; i < 100; ++i)
        input[i].hnrDb = i < 50 ? -10.0f : 30.0f;
    input.back().hnrDb = 1e8f;
    const auto result = calibrate(input);
    ASSERT_TRUE(result.ok);
    // Middle pair is -1 and 3; 99 deviations from the midpoint are exactly 2.
    EXPECT_EQ(result.profile.mu[3], 1.0);
    EXPECT_DOUBLE_EQ(result.profile.sigma[3], 2.0 * 1.4826);
    std::reverse(input.begin(), input.end());
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i].frameIndex = static_cast<std::int64_t>(i) * 512;
    const auto reversed = calibrate(input);
    ASSERT_TRUE(reversed.ok);
    EXPECT_EQ(reversed.profile.mu, result.profile.mu);
    EXPECT_EQ(reversed.profile.sigma, result.profile.sigma);
}

TEST(VoiceProfileTest, FloatConfidenceBelowAtAndAboveThreshold) {
    for (const float confidence : {std::nextafter(0.7f, 0.0f), 0.7f, std::nextafter(0.7f, 1.0f)}) {
        SCOPED_TRACE(confidence);
        auto input = frames();
        for (auto &f : input)
            f.pitchConfidence = confidence;
        const auto result = calibrate(input);
        const bool accepted = confidence >= 0.7f;
        EXPECT_EQ(result.ok, accepted);
        EXPECT_EQ(result.diagnostics.eligibleFrames, accepted ? 100u : 0u);
        EXPECT_EQ(result.diagnostics.rejectedFrames, accepted ? 0u : 100u);
    }
}

TEST(VoiceProfileTest, RequiresOneHundredFramesAndOneSecondBetweenEligibleEndpoints) {
    EXPECT_EQ(calibrate({}).error, "insufficient eligible frames");
    EXPECT_EQ(calibrate(frames(99)).error, "insufficient eligible frames");
    auto exact = frames(100, 480);
    exact.back().frameIndex = exact.front().frameIndex + 47999;
    EXPECT_EQ(calibrate(exact).error, "insufficient time span");
    ++exact.back().frameIndex;
    EXPECT_TRUE(calibrate(exact).ok);
}

TEST(VoiceProfileTest, RejectsInvalidFlagsBoundsAndNonFiniteFeatures) {
    auto invalid = frames(13);
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto inf = std::numeric_limits<float>::infinity();
    invalid[0].voiced = false;
    invalid[1].validFlags &= ~ModulationFrame::ValidPitch;
    invalid[2].validFlags &= ~ModulationFrame::ValidSpectral;
    invalid[3].validFlags &= ~ModulationFrame::ValidHnr;
    invalid[4].freqHz = nan;
    invalid[5].freqHz = 0;
    invalid[6].spectralCentroidHz = inf;
    invalid[7].spectralCentroidHz = -1;
    invalid[8].spectralFlatness = nan;
    invalid[9].spectralFlatness = 1.01f;
    invalid[10].spectralFlatness = -0.01f;
    invalid[11].hnrDb = -inf;
    invalid[12].pitchConfidence = inf;
    const auto result = calibrate(invalid);
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.diagnostics.eligibleFrames, 0u);
    EXPECT_EQ(result.diagnostics.rejectedFrames, invalid.size());
}

TEST(VoiceProfileTest, SilenceDoesNotCalibrateThroughPcmEntryPoint) {
    const std::vector<float> silence(54000);
    const auto result =
        VoiceProfile::calibrate(silence.data(), silence.size(), 48000, VoiceProfileIdentity::Chest);
    EXPECT_FALSE(result.ok);
    EXPECT_GE(result.diagnostics.totalFrames, 100u);
    EXPECT_EQ(result.diagnostics.eligibleFrames, 0u);
    EXPECT_FALSE(result.profile.present);
}

TEST(VoiceProfileTest, CapsAnalysisAndRejectsInvalidFormantsAtomically) {
    VoiceAnalysis analysis;
    analysis.formants = {{500, -10}, {700, -20}, {900, -30}, {1200, -40}};
    analysis.dynamicBands.resize(10);
    analysis.staticCarveBands.resize(10);
    analysis.sidechainBands.resize(10);
    analysis.boom = analysis.resonance = analysis.sibilance = true;
    const auto input = frames();
    auto valid = calibrate(input, &analysis);
    ASSERT_TRUE(valid.ok);
    EXPECT_EQ(valid.profile.formantCount, 3u);
    EXPECT_EQ(valid.profile.formants, (std::array{500.0, 700.0, 900.0}));
    EXPECT_EQ(valid.profile.dynamicBandCount, 8u);
    EXPECT_EQ(valid.profile.staticCarveBandCount, 8u);
    EXPECT_EQ(valid.profile.sidechainBandCount, 8u);
    EXPECT_TRUE(valid.profile.boom && valid.profile.resonance && valid.profile.sibilance);

    for (float bad : {700.0f, 199.0f, std::numeric_limits<float>::infinity()}) {
        analysis.formants[2].first = bad;
        const auto result = calibrate(input, &analysis);
        EXPECT_EQ(result.error, "invalid profile");
        EXPECT_FALSE(result.profile.present);
        EXPECT_FALSE(result.profile.calibrated);
        EXPECT_EQ(result.profile.formantCount, 0u);
        EXPECT_EQ(result.profile.dynamicBandCount, 0u);
        EXPECT_EQ(result.diagnostics.eligibleFrames, 100u);
    }
}

TEST(VoiceProfileTest, ValidationRejectsMalformedProfileStorage) {
    const auto result = calibrate(frames());
    ASSERT_TRUE(result.ok);
    const auto good = result.profile;
    auto malformed = good;
    malformed.dynamicBandCount = 9;
    EXPECT_FALSE(malformed.valid());
    malformed = good;
    malformed.staticCarveBandCount = 9;
    EXPECT_FALSE(malformed.valid());
    malformed = good;
    malformed.sidechainBandCount = 9;
    EXPECT_FALSE(malformed.valid());
    malformed = good;
    malformed.formantCount = 4;
    EXPECT_FALSE(malformed.valid());
    malformed = good;
    malformed.eligibleFrameCount = 99;
    EXPECT_FALSE(malformed.valid());
    malformed = good;
    malformed.sigma[2] = 0.24;
    EXPECT_FALSE(malformed.valid());
    malformed = good;
    malformed.sampleRate = -1;
    EXPECT_FALSE(malformed.valid());
    malformed = good;
    malformed.mu[0] = std::numeric_limits<double>::quiet_NaN();
    EXPECT_FALSE(malformed.valid());
}
} // namespace
