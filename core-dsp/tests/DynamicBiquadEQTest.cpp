#include "dsp/DynamicBiquadEQ.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numeric>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr double kSampleRate = 48000.0;
constexpr double kPi = 3.14159265358979323846;

} // namespace

TEST(DynamicBiquadEQTest, LegacyBandAggregateInitializationPreservesIsActive) {
    const dsp::DynamicBandConfig band{1000.0f, 2.0f, -40.0f, 4.0f, 2.0f, 50.0f, -9.0f, false};
    EXPECT_FALSE(band.isActive);
    EXPECT_FLOAT_EQ(band.reductionScale, 1.0f);

    constexpr std::size_t frames = 480;
    dsp::DynamicBiquadEQ eq(kSampleRate, 1);
    eq.prepare(frames);
    eq.setBands(&band, 1);
    std::array<float, frames> dry{};
    for (std::size_t i = 0; i < frames; ++i) {
        dry[i] = static_cast<float>(0.5 * std::sin(2.0 * kPi * band.frequencyHz * i / kSampleRate));
    }
    auto wet = dry;
    eq.processMonoInPlace(wet.data(), frames);
    EXPECT_EQ(wet, dry);
    EXPECT_EQ(eq.lastBandReductionDb(0), 0.0f);
    EXPECT_TRUE(std::isnan(eq.lastBandDetectorDb(0, 0)));
}

TEST(DynamicBiquadEQTest, DynamicEqInitializesDefaultBand) {
    constexpr std::size_t frames = 256;
    for (float scale : {0.5f, 1.0f}) {
        dsp::DynamicBiquadEQ eq(kSampleRate, 1);
        eq.prepare(frames);
        dsp::DynamicBandConfig band{};
        if (scale != 1.0f) {
            band.reductionScale = scale;
        }

        std::array<float, frames> input{}, output{};
        for (std::size_t block = 0; block < 96; ++block) {
            for (std::size_t i = 0; i < frames; ++i) {
                const double phase = 2.0 * kPi * band.frequencyHz * (block * frames + i);
                input[i] =
                    static_cast<float>(std::pow(10.0, -6.0 / 20.0) * std::sin(phase / kSampleRate));
            }
            output = input;
            eq.updateBands(&band, 1);
            eq.processMonoInPlace(output.data(), frames);
        }

        const float detector = eq.lastBandDetectorDb(0, 0);
        const float gain = eq.lastBandReductionDb(0);
        const double inputEnergy =
            std::inner_product(input.begin(), input.end(), input.begin(), 0.0);
        const double outputEnergy =
            std::inner_product(output.begin(), output.end(), output.begin(), 0.0);
        const double pcmGain = 10.0 * std::log10(outputEnergy / inputEnergy);
        const auto metrics = (::testing::Message() << "scale=" << scale << " detector=" << detector
                                                   << " gain=" << gain << " PCM gain=" << pcmGain)
                                 .GetString();
        SCOPED_TRACE(metrics);
        RecordProperty(scale == 0.5f ? "half_scale" : "full_scale", metrics);
        EXPECT_GT(detector, band.thresholdDb + 10.0f);
        const float expectedGain = std::max(band.depthDb, (detector - band.thresholdDb) *
                                                              (1.0f / band.ratio - 1.0f) * scale);
        EXPECT_NEAR(gain, expectedGain, 0.01f);
        EXPECT_NEAR(pcmGain, gain, 0.15);

        band.depthDb = -1.0f;
        eq.updateBands(&band, 1);
        EXPECT_EQ(eq.lastBandDetectorDb(0, 0), detector);
        EXPECT_EQ(eq.lastBandReductionDb(0), gain);
        output = input;
        eq.processMonoInPlace(output.data(), frames);
        EXPECT_NEAR(eq.lastBandReductionDb(0), -1.0f, 0.01f);
    }
}

TEST(DynamicBiquadEQTest, BasicProcessingFinite) {
    dsp::DynamicBiquadEQ eq(48000, 2);
    dsp::DynamicBandConfig band;
    band.frequencyHz = 1000.0f;
    band.thresholdDb = -40.0f;
    band.ratio = 4.0f;
    band.depthDb = -6.0f;
    std::vector<dsp::DynamicBandConfig> bands = {band};
    eq.setBands(bands);
    eq.prepare(512);

    std::vector<float> buf(2 * 512);
    for (std::size_t i = 0; i < 512; ++i) {
        float s = 0.5f * static_cast<float>(std::sin(2.0 * kPi * 1000.0 * i / kSampleRate));
        buf[2 * i] = s;
        buf[2 * i + 1] = s;
    }
    float *chs[2] = {buf.data(), buf.data() + 512};
    eq.process(chs, 2, 512);
    for (float v : buf) {
        EXPECT_TRUE(std::isfinite(v));
    }
}

TEST(DynamicBiquadEQTest, StereoInPlace) {
    dsp::DynamicBiquadEQ eq;
    dsp::DynamicBandConfig band;
    band.frequencyHz = 500.0f;
    std::vector<dsp::DynamicBandConfig> bands = {band};
    eq.setBands(bands);
    eq.prepare(256);
    std::vector<float> buf(2 * 256, 0.1f);
    eq.processStereoInPlace(buf.data(), 256);
    for (float v : buf) {
        EXPECT_TRUE(std::isfinite(v));
    }
}

TEST(DynamicBiquadEQTest, MonoInPlace) {
    dsp::DynamicBiquadEQ eq;
    std::vector<dsp::DynamicBandConfig> bands;
    dsp::DynamicBandConfig band;
    band.frequencyHz = 200.0f;
    bands.push_back(band);
    eq.setBands(bands.data(), bands.size());
    eq.processMonoInPlace(nullptr, 0);
    std::vector<float> mono(128, 0.2f);
    eq.processMonoInPlace(mono.data(), 128);
    for (float v : mono) {
        EXPECT_TRUE(std::isfinite(v));
    }
}

TEST(DynamicBiquadEQTest, FrequencyResponseSize) {
    dsp::DynamicBiquadEQ eq(48000, 1);
    auto resp = eq.getFrequencyResponse(64);
    EXPECT_EQ(resp.size(), 64u);
    for (float v : resp) {
        EXPECT_TRUE(std::isfinite(v));
    }
}

TEST(DynamicBiquadEQTest, NullAndZeroSafe) {
    dsp::DynamicBiquadEQ eq;
    eq.process(nullptr, 0, 0);
    eq.processStereoInPlace(nullptr, 10);
    eq.processMonoInPlace(nullptr, 10);
    EXPECT_TRUE(true);
}
