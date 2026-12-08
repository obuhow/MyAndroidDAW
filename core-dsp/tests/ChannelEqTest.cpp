#include "dsp/ChannelEq.h"
#include "dsp/BiquadFilter.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr double kSampleRate = 48000.0;
constexpr double kPi = 3.14159265358979323846;

void configureEq(dsp::ChannelEq &eq, const dsp::ChannelEqParams &params) {
    eq.prepare(kSampleRate);
    eq.setParams(params);
}

// Processes a steady sine through the stereo path and returns the gain of the
// settled output relative to the input in dB.
double measureStereoSteadyGainDb(dsp::ChannelEq &eq, double freqHz, std::size_t numFrames = 96000,
                                 std::size_t blockSize = 480) {
    std::vector<float> buffer(2 * blockSize);
    const double amplitude = 0.5;
    double squareSum = 0.0;
    std::size_t measuredSamples = 0;
    const std::size_t warmupFrames = numFrames / 3;

    for (std::size_t frame = 0; frame < numFrames; frame += blockSize) {
        for (std::size_t i = 0; i < blockSize; ++i) {
            const double t = static_cast<double>(frame + i) / kSampleRate;
            const double sample = amplitude * std::sin(2.0 * kPi * freqHz * t);
            buffer[2 * i] = static_cast<float>(sample);
            buffer[2 * i + 1] = static_cast<float>(sample);
        }
        eq.processStereoInPlace(buffer.data(), blockSize);
        if (frame >= warmupFrames) {
            for (std::size_t i = 0; i < 2 * blockSize; ++i) {
                squareSum += static_cast<double>(buffer[i]) * static_cast<double>(buffer[i]);
            }
            measuredSamples += 2 * blockSize;
        }
    }

    const double outputRms = std::sqrt(squareSum / static_cast<double>(measuredSamples));
    const double inputRms = amplitude / std::sqrt(2.0);
    return 20.0 * std::log10(outputRms / inputRms);
}

} // namespace

TEST(ChannelEqTest, DisabledIsBitExactPassthrough) {
    dsp::ChannelEqParams params;
    // Non-default band values, but the EQ stays disabled: everything must be
    // passed through bit-exactly.
    params.hpfEnabled = true;
    params.hpfFreqHz = 120.0f;
    params.lowGainDb = 6.0f;
    params.midGainDb = -4.0f;
    params.midFreqHz = 2000.0f;
    params.highGainDb = 3.0f;

    dsp::ChannelEq eq;
    configureEq(eq, params);

    std::vector<float> buffer(2048);
    for (std::size_t i = 0; i < buffer.size(); ++i) {
        buffer[i] = 0.75f * std::sin(2.0 * kPi * 220.0 * static_cast<double>(i) / kSampleRate) +
                    0.1f * static_cast<float>(i % 7);
    }
    const std::vector<float> expected = buffer;

    eq.processStereoInPlace(buffer.data(), buffer.size() / 2);

    EXPECT_EQ(expected, buffer);
}

TEST(ChannelEqTest, HpfAttenuatesLowAndPassesHigh) {
    dsp::ChannelEqParams params;
    params.enabled = true;
    params.hpfEnabled = true;
    params.hpfFreqHz = 200.0f;

    dsp::ChannelEq eq;
    configureEq(eq, params);

    EXPECT_LE(measureStereoSteadyGainDb(eq, 40.0), -12.0);
    EXPECT_NEAR(measureStereoSteadyGainDb(eq, 2000.0), 0.0, 0.5);
}

TEST(ChannelEqTest, LowShelfBoostAndCut) {
    dsp::ChannelEqParams params;
    params.enabled = true;

    params.lowGainDb = 6.0f;
    dsp::ChannelEq boostEq;
    configureEq(boostEq, params);
    EXPECT_NEAR(measureStereoSteadyGainDb(boostEq, 50.0), 6.0, 0.7);
    EXPECT_NEAR(measureStereoSteadyGainDb(boostEq, 2000.0), 0.0, 0.5);

    params.lowGainDb = -6.0f;
    dsp::ChannelEq cutEq;
    configureEq(cutEq, params);
    EXPECT_NEAR(measureStereoSteadyGainDb(cutEq, 50.0), -6.0, 0.7);
    EXPECT_NEAR(measureStereoSteadyGainDb(cutEq, 2000.0), 0.0, 0.5);
}

TEST(ChannelEqTest, MidPeakBoostAndCut) {
    dsp::ChannelEqParams params;
    params.enabled = true;
    params.midFreqHz = 1000.0f;

    params.midGainDb = 6.0f;
    dsp::ChannelEq boostEq;
    configureEq(boostEq, params);
    EXPECT_NEAR(measureStereoSteadyGainDb(boostEq, 1000.0), 6.0, 0.7);
    EXPECT_NEAR(measureStereoSteadyGainDb(boostEq, 100.0), 0.0, 0.5);

    params.midGainDb = -6.0f;
    dsp::ChannelEq cutEq;
    configureEq(cutEq, params);
    EXPECT_NEAR(measureStereoSteadyGainDb(cutEq, 1000.0), -6.0, 0.7);
    EXPECT_NEAR(measureStereoSteadyGainDb(cutEq, 100.0), 0.0, 0.5);
}

TEST(ChannelEqTest, HighShelfBoostAndCut) {
    dsp::ChannelEqParams params;
    params.enabled = true;

    params.highGainDb = 6.0f;
    dsp::ChannelEq boostEq;
    configureEq(boostEq, params);
    EXPECT_NEAR(measureStereoSteadyGainDb(boostEq, 12000.0), 6.0, 0.7);
    EXPECT_NEAR(measureStereoSteadyGainDb(boostEq, 500.0), 0.0, 0.5);

    params.highGainDb = -6.0f;
    dsp::ChannelEq cutEq;
    configureEq(cutEq, params);
    EXPECT_NEAR(measureStereoSteadyGainDb(cutEq, 12000.0), -6.0, 0.7);
    EXPECT_NEAR(measureStereoSteadyGainDb(cutEq, 500.0), 0.0, 0.5);
}

TEST(ChannelEqTest, MagnitudeCurveMatchesSteadyStateGain) {
    dsp::ChannelEqParams params;
    params.enabled = true;
    params.hpfEnabled = true;
    params.hpfFreqHz = 200.0f;
    params.lowGainDb = 4.0f;
    params.midGainDb = -3.0f;
    params.midFreqHz = 2000.0f;
    params.highGainDb = 5.0f;

    dsp::ChannelEq eq;
    configureEq(eq, params);

    for (const double freqHz : {60.0, 150.0, 400.0, 2000.0, 6000.0, 12000.0}) {
        const float predictedDb = eq.magnitudeDbAt(freqHz);
        const double measuredDb = measureStereoSteadyGainDb(eq, freqHz);
        EXPECT_NEAR(predictedDb, measuredDb, 0.5) << "at " << freqHz << " Hz";
    }

    // Disabled EQ reports a flat curve.
    dsp::ChannelEqParams disabledParams;
    dsp::ChannelEq disabledEq;
    configureEq(disabledEq, disabledParams);
    EXPECT_EQ(disabledEq.magnitudeDbAt(1000.0), 0.0f);
}

TEST(ChannelEqTest, MonoPathMatchesStereoPath) {
    dsp::ChannelEqParams params;
    params.enabled = true;
    params.hpfEnabled = true;
    params.hpfFreqHz = 100.0f;
    params.lowGainDb = 3.0f;
    params.midGainDb = -2.0f;
    params.midFreqHz = 1500.0f;
    params.highGainDb = 4.0f;

    dsp::ChannelEq monoEq;
    configureEq(monoEq, params);
    dsp::ChannelEq stereoEq;
    configureEq(stereoEq, params);

    const std::size_t numFrames = 4096;
    std::vector<float> mono(numFrames);
    std::vector<float> stereo(2 * numFrames);
    for (std::size_t i = 0; i < numFrames; ++i) {
        const double sample =
            0.5 * std::sin(2.0 * kPi * 300.0 * static_cast<double>(i) / kSampleRate);
        mono[i] = static_cast<float>(sample);
        stereo[2 * i] = static_cast<float>(sample);
        stereo[2 * i + 1] = static_cast<float>(sample);
    }

    monoEq.processMonoInPlace(mono.data(), numFrames);
    stereoEq.processStereoInPlace(stereo.data(), numFrames);

    for (std::size_t i = 0; i < numFrames; ++i) {
        EXPECT_EQ(mono[i], stereo[2 * i]) << "left channel differs at frame " << i;
        EXPECT_EQ(mono[i], stereo[2 * i + 1]) << "right channel differs at frame " << i;
    }
}

TEST(ChannelEqTest, ParameterJumpsAndExtremeValuesStayFinite) {
    dsp::ChannelEq eq;
    eq.prepare(kSampleRate);

    const float nanValue = std::numeric_limits<float>::quiet_NaN();
    const float infValue = std::numeric_limits<float>::infinity();

    std::vector<float> buffer(512);
    for (std::size_t i = 0; i < buffer.size(); ++i) {
        buffer[i] = 0.4f * std::sin(2.0 * kPi * 330.0 * static_cast<double>(i) / kSampleRate);
    }

    const std::vector<dsp::ChannelEqParams> crazyParamSets = {
        {true, true, nanValue, nanValue, nanValue, nanValue, nanValue},
        {true, true, 0.0f, 100.0f, 100.0f, 0.0f, 100.0f},
        {true, false, 300.0f, -12.0f, 12.0f, 6000.0f, -12.0f},
        {true, true, infValue, -infValue, infValue, infValue, -infValue},
        {true, true, 20.0f, 12.0f, -12.0f, 250.0f, 12.0f},
    };

    for (const auto &crazyParams : crazyParamSets) {
        eq.setParams(crazyParams);
        eq.processStereoInPlace(buffer.data(), buffer.size() / 2);
        for (const float sample : buffer) {
            EXPECT_TRUE(std::isfinite(sample));
        }
    }

    // Long silence stays finite (the filter tail decays, denormals are flushed).
    std::vector<float> silence(2 * 48000, 0.0f);
    eq.processStereoInPlace(silence.data(), silence.size() / 2);
    for (const float sample : silence) {
        EXPECT_TRUE(std::isfinite(sample));
    }

    // After a reset the filter states are cleared and silence stays bit-exact.
    eq.reset();
    std::vector<float> freshSilence(2 * 48000, 0.0f);
    eq.processStereoInPlace(freshSilence.data(), freshSilence.size() / 2);
    for (const float sample : freshSilence) {
        EXPECT_TRUE(std::isfinite(sample));
        EXPECT_EQ(sample, 0.0f);
    }

    // Non-finite input samples are treated as silence, never propagated.
    std::vector<float> poisoned = buffer;
    poisoned[0] = nanValue;
    poisoned[3] = infValue;
    eq.processStereoInPlace(poisoned.data(), poisoned.size() / 2);
    for (const float sample : poisoned) {
        EXPECT_TRUE(std::isfinite(sample));
    }

    // Null buffers must not crash.
    eq.processStereoInPlace(nullptr, 128);
    eq.processMonoInPlace(nullptr, 128);
}

TEST(ChannelEqTest, PlaybackEditsFollowTenMillisecondParameterSmoothing) {
    for (const double rate : {44100.0, 48000.0, 96000.0}) {
        for (const std::size_t block : {128U, 191U, 256U, 1024U}) {
            for (const int signal : {0, 1, 2}) {
                SCOPED_TRACE(testing::Message() << rate << '/' << block << '/' << signal);
                const std::size_t edit = 3 * block;
                const auto frames = edit + static_cast<std::size_t>(rate / 4);
                dsp::ChannelEqParams params;
                params.enabled = true;
                params.midGainDb = -6.0f;
                dsp::ChannelEq stereo;
                dsp::ChannelEq mono;
                stereo.prepare(rate);
                mono.prepare(rate);
                stereo.setParams(params);
                mono.setParams(params);
                std::vector<float> pcm(frames * 2), left(frames), rightReference(frames);
                std::uint32_t noise = 17;
                for (std::size_t i = 0; i < frames; ++i) {
                    noise = 1664525U * noise + 1013904223U;
                    const float random = static_cast<float>(noise >> 8) / 8388608.0f - 1.0f;
                    const float sine = static_cast<float>(std::sin(2 * kPi * 2000 * i / rate));
                    const float impulse = i == edit - 1 ? 1.0f : 0.0f;
                    left[i] = pcm[2 * i] = 0.1f * (signal == 0   ? sine
                                                   : signal == 1 ? random
                                                                 : impulse);
                    pcm[2 * i + 1] = signal == 1 ? 0.07f * sine : left[i];
                }
                // Closed-form exponential, with independently evaluated RBJ
                // peaking coefficients and separate transposed states for L/R.
                auto expectedLeft = left;
                double state[2][2]{};
                for (std::size_t i = 0; i < frames; ++i) {
                    const double p =
                        i < edit ? 0.0
                                 : -std::expm1(-static_cast<double>(i - edit + 1) / (rate * 0.010));
                    const double w = 2 * kPi * (1000 + p * 1000) / rate;
                    const double a = std::sin(w) / 2;
                    const double amp = std::pow(10.0, (-6 + p * 15) / 40);
                    const double normalize = 1 + a / amp;
                    const double c = -2 * std::cos(w) / normalize;
                    for (std::size_t ch = 0; ch < 2; ++ch) {
                        const double x = pcm[2 * i + ch];
                        const double y = (1 + a * amp) / normalize * x + state[ch][0];
                        state[ch][0] = c * (x - y) + state[ch][1];
                        state[ch][1] =
                            (1 - a * amp) / normalize * x - (1 - a / amp) / normalize * y;
                        (ch == 0 ? expectedLeft : rightReference)[i] = static_cast<float>(y);
                    }
                }
                for (std::size_t i = 0; i < frames; i += block) {
                    if (i == edit) {
                        params.midGainDb = 9.0f;
                        params.midFreqHz = 2000.0f;
                    }
                    stereo.setParams(params);
                    mono.setParams(params);
                    const auto n = std::min(block, frames - i);
                    stereo.processStereoInPlace(pcm.data() + 2 * i, n);
                    mono.processMonoInPlace(left.data() + i, n);
                }
                float error = 0.0f, jump = 0.0f, stereoError = 0.0f, boundaryError = 0.0f;
                for (std::size_t i = 0; i < frames; ++i) {
                    error = std::max({error, std::abs(pcm[2 * i] - expectedLeft[i]),
                                      std::abs(pcm[2 * i + 1] - rightReference[i])});
                    stereoError = std::max(stereoError, std::abs(pcm[2 * i] - left[i]));
                    if (signal != 1) {
                        stereoError = std::max(stereoError, std::abs(pcm[2 * i] - pcm[2 * i + 1]));
                    }
                    if (i != 0 && i % block == 0) {
                        const float step = pcm[2 * i] - pcm[2 * (i - 1)];
                        jump = std::max(jump, std::abs(step));
                        boundaryError =
                            std::max(boundaryError,
                                     std::abs(step - (expectedLeft[i] - expectedLeft[i - 1])));
                    }
                }
                const float response = stereo.magnitudeDbAt(2000.0);
                std::printf(
                    "%.0f/%zu/%d error=%.9g jump=%.9g boundaryError=%.9g LR/mono=%.9g dB=%.6f\n",
                    rate, block, signal, error, jump, boundaryError, stereoError, response);
                EXPECT_LE(error, 2e-6f);
                EXPECT_LE(boundaryError, 2e-6f);
                EXPECT_EQ(stereoError, 0.0f);
                EXPECT_NEAR(response, 9.0f, 1e-5f);
            }
        }
    }
}

TEST(BiquadFilterTest, BypassAndResetAreBitExact) {
    dsp::BiquadFilter filter;
    filter.configure(dsp::BiquadType::Bypass, kSampleRate, 1000.0, 0.7071);

    std::vector<float> buffer(256);
    for (std::size_t i = 0; i < buffer.size(); ++i) {
        buffer[i] = 0.25f * static_cast<float>(i % 5) - 0.5f;
    }
    const std::vector<float> expected = buffer;

    filter.processStereoInPlace(buffer.data(), buffer.size() / 2);
    EXPECT_EQ(expected, buffer);

    // A configured section is silent after reset with zero input.
    filter.configure(dsp::BiquadType::Peaking, kSampleRate, 1000.0, 1.0, 6.0);
    filter.reset();
    std::vector<float> silence(buffer.size(), 0.0f);
    filter.processStereoInPlace(silence.data(), silence.size() / 2);
    for (const float sample : silence) {
        EXPECT_EQ(sample, 0.0f);
    }
}
