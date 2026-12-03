#include "dsp/DynamicBiquadEQ.h"

#include <cmath>
#include <cstddef>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr double kSampleRate = 48000.0;
constexpr double kPi = 3.14159265358979323846;

} // namespace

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
