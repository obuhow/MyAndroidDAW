#include "dsp/MasterLimiter.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr double kSampleRate = 48000.0;
constexpr double kPi = 3.14159265358979323846;

double linearFromDb(float db) { return std::pow(10.0, static_cast<double>(db) / 20.0); }

void fillSine(std::vector<float> &stereoInterleaved, double freqHz, double amplitude,
              std::size_t startFrame) {
    for (std::size_t i = 0; i < stereoInterleaved.size() / 2; ++i) {
        const double sample =
            amplitude *
            std::sin(2.0 * kPi * freqHz * static_cast<double>(startFrame + i) / kSampleRate);
        stereoInterleaved[2 * i] = static_cast<float>(sample);
        stereoInterleaved[2 * i + 1] = static_cast<float>(sample);
    }
}

void configureLimiter(dsp::MasterLimiter &limiter, const dsp::MasterLimiterParams &params) {
    limiter.prepare(kSampleRate);
    limiter.setParams(params);
}

} // namespace

TEST(MasterLimiterTest, DisabledIsBitExactPassthrough) {
    dsp::MasterLimiterParams params;
    // Non-default settings, but the limiter stays disabled.
    params.ceilingDb = -1.0f;
    params.releaseMs = 30.0f;

    dsp::MasterLimiter limiter;
    configureLimiter(limiter, params);

    std::vector<float> buffer(2048);
    fillSine(buffer, 220.0, 1.5, 0);
    const std::vector<float> expected = buffer;

    limiter.processStereoInPlace(buffer.data(), buffer.size() / 2);

    EXPECT_EQ(expected, buffer);
    EXPECT_EQ(limiter.lastGainReductionDb(), 0.0f);
}

TEST(MasterLimiterTest, SignalBelowCeilingIsUntouched) {
    dsp::MasterLimiterParams params;
    params.enabled = true;
    params.ceilingDb = -0.3f;

    dsp::MasterLimiter limiter;
    configureLimiter(limiter, params);

    std::vector<float> buffer(9600);
    fillSine(buffer, 220.0, 0.5, 0);
    const std::vector<float> expected = buffer;

    limiter.processStereoInPlace(buffer.data(), buffer.size() / 2);

    EXPECT_EQ(expected, buffer);
    EXPECT_EQ(limiter.lastGainReductionDb(), 0.0f);
}

TEST(MasterLimiterTest, OverloadedSignalIsLimited) {
    dsp::MasterLimiterParams params;
    params.enabled = true;
    params.ceilingDb = -0.3f;

    dsp::MasterLimiter limiter;
    configureLimiter(limiter, params);

    // +6 dBFS over full scale.
    std::vector<float> buffer(9600);
    fillSine(buffer, 220.0, 2.0, 0);

    limiter.processStereoInPlace(buffer.data(), buffer.size() / 2);

    const double ceiling = linearFromDb(params.ceilingDb);
    for (const float sample : buffer) {
        EXPECT_LE(std::abs(sample), ceiling + 1e-5);
        EXPECT_TRUE(std::isfinite(sample));
    }
    EXPECT_LT(limiter.lastGainReductionDb(), -5.0f);
}

TEST(MasterLimiterTest, StereoLinkAppliesSameGainToBothChannels) {
    dsp::MasterLimiterParams params;
    params.enabled = true;
    params.ceilingDb = -0.3f;

    dsp::MasterLimiter limiter;
    configureLimiter(limiter, params);

    // Overload only in the left channel, a moderate signal in the right one.
    std::vector<float> buffer(9600);
    for (std::size_t i = 0; i < buffer.size() / 2; ++i) {
        const double t = static_cast<double>(i) / kSampleRate;
        buffer[2 * i] = static_cast<float>(2.0 * std::sin(2.0 * kPi * 220.0 * t));
        buffer[2 * i + 1] = static_cast<float>(0.25 * std::sin(2.0 * kPi * 220.0 * t));
    }

    limiter.processStereoInPlace(buffer.data(), buffer.size() / 2);

    // The right channel is attenuated by the same gain reduction caused by the
    // overloaded left channel, so the R/L ratio is preserved at the frame where
    // the left channel peaks (gain there is exactly ceiling / 2.0).
    const double ceiling = linearFromDb(params.ceilingDb);
    std::size_t peakFrame = 0;
    float maxLeft = 0.0f;
    for (std::size_t i = 0; i < buffer.size() / 2; ++i) {
        if (std::abs(buffer[2 * i]) > maxLeft) {
            maxLeft = std::abs(buffer[2 * i]);
            peakFrame = i;
        }
    }

    EXPECT_NEAR(maxLeft, ceiling, 1e-5);
    // Before limiting the ratio was R / L = 0.125 at the peak frame; the linked
    // gain keeps it after limiting (modulo the final safety clamp).
    const float rightAtPeak = buffer[2 * peakFrame + 1];
    EXPECT_NEAR(rightAtPeak / maxLeft, 0.125, 0.01);
    EXPECT_NEAR(rightAtPeak, 0.25 * ceiling / 2.0, 0.01);
    EXPECT_LT(limiter.lastGainReductionDb(), -5.0f);
}

TEST(MasterLimiterTest, GainRecoversAfterPeakWithinReleaseTime) {
    dsp::MasterLimiterParams params;
    params.enabled = true;
    params.ceilingDb = -0.3f;
    params.releaseMs = 80.0f;

    dsp::MasterLimiter limiter;
    configureLimiter(limiter, params);

    const std::size_t blockSize = 480;

    // Loud block pulls the gain down.
    std::vector<float> loud(2 * blockSize);
    fillSine(loud, 220.0, 2.0, 0);
    limiter.processStereoInPlace(loud.data(), blockSize);
    EXPECT_LT(limiter.lastGainReductionDb(), -5.0f);

    // Three release constants of silence let the gain recover to ~95%.
    const std::size_t silenceFrames = 3 * static_cast<std::size_t>(kSampleRate * 0.080);
    std::vector<float> silence(2 * blockSize, 0.0f);
    for (std::size_t frame = 0; frame < silenceFrames; frame += blockSize) {
        limiter.processStereoInPlace(silence.data(), blockSize);
    }

    // A signal well below the ceiling comes out at (almost) unity again.
    std::vector<float> tail(2 * blockSize);
    fillSine(tail, 500.0, 0.5, 0);
    limiter.processStereoInPlace(tail.data(), blockSize);

    float peak = 0.0f;
    for (const float sample : tail) {
        peak = std::max(peak, std::abs(sample));
    }
    EXPECT_GE(peak, 0.45f); // 95% of the 3 * releaseMs recovery target
    EXPECT_GT(limiter.lastGainReductionDb(), -1.0f);
}

TEST(MasterLimiterTest, ZeroCeilingClampsToUnity) {
    dsp::MasterLimiterParams params;
    params.enabled = true;
    params.ceilingDb = 0.0f;

    dsp::MasterLimiter limiter;
    configureLimiter(limiter, params);

    std::vector<float> buffer(9600);
    fillSine(buffer, 220.0, 1.5, 0);

    limiter.processStereoInPlace(buffer.data(), buffer.size() / 2);

    for (const float sample : buffer) {
        EXPECT_LE(std::abs(sample), 1.0 + 1e-5);
    }
    EXPECT_LT(limiter.lastGainReductionDb(), -2.0f);
}

TEST(MasterLimiterTest, NonFiniteInputAndNullptrStaySafe) {
    dsp::MasterLimiterParams params;
    params.enabled = true;

    dsp::MasterLimiter limiter;
    configureLimiter(limiter, params);

    const float nanValue = std::numeric_limits<float>::quiet_NaN();
    const float infValue = std::numeric_limits<float>::infinity();

    std::vector<float> buffer(512);
    fillSine(buffer, 220.0, 0.5, 0);
    buffer[0] = nanValue;
    buffer[3] = infValue;
    buffer[4] = -infValue;

    limiter.processStereoInPlace(buffer.data(), buffer.size() / 2);
    for (const float sample : buffer) {
        EXPECT_TRUE(std::isfinite(sample));
    }

    // Long silence stays finite and the gain reduction resets to zero.
    std::vector<float> silence(2 * 48000, 0.0f);
    limiter.processStereoInPlace(silence.data(), silence.size() / 2);
    for (const float sample : silence) {
        EXPECT_TRUE(std::isfinite(sample));
    }

    // Null buffer must not crash.
    limiter.processStereoInPlace(nullptr, 128);
    EXPECT_EQ(limiter.lastGainReductionDb(), 0.0f);
}

TEST(MasterLimiterTest, ParameterJumpsBetweenBlocksStayFinite) {
    dsp::MasterLimiter limiter;
    limiter.prepare(kSampleRate);

    const dsp::MasterLimiterParams paramSets[] = {
        {true, -0.3f, 80.0f},  {true, 0.0f, 10.0f},     {false, -6.0f, 500.0f},
        {true, -6.0f, 500.0f}, {true, 100.0f, -100.0f},
    };

    std::vector<float> buffer(2 * 480);
    for (const auto &params : paramSets) {
        limiter.setParams(params);
        fillSine(buffer, 220.0, 1.2, 0);
        limiter.processStereoInPlace(buffer.data(), buffer.size() / 2);
        for (const float sample : buffer) {
            EXPECT_TRUE(std::isfinite(sample));
        }
    }
}
