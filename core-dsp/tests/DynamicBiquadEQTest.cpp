#include "dsp/DynamicBiquadEQ.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <numeric>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr double kSampleRate = 48000.0;
constexpr double kPi = 3.14159265358979323846;

} // namespace

TEST(DynamicBiquadEQTest, DynamicEqSkipsIdenticalCoefficientUpdates) {
    dsp::DynamicBiquadEQ eq(kSampleRate, 2);
    dsp::DynamicBandConfig band{1000, 2, 0, 4, 0.5f, 50, -0.25f};
    eq.setBand(0, band);
    std::array<dsp::BiquadFilter, 2> reference;
    const auto compare = [&](double rate, float leftGain, bool expectChanging) {
        float previousGain = eq.lastBandReductionDb(0, 0);
        bool changed = false;
        for (int frame = 0; frame < 2048; ++frame) {
            const float wave = static_cast<float>(0.5 * std::sin(2 * kPi * frame / 48));
            const std::array<float, 2> dry{wave, wave * 0.0001f};
            auto wet = dry;
            eq.processStereoInPlace(wet.data(), 1);
            for (std::size_t ch = 0; ch < wet.size(); ++ch) {
                const float gain = eq.lastBandReductionDb(0, ch);
                reference[ch].configure(dsp::BiquadType::Peaking, rate, band.frequencyHz, band.q,
                                        gain);
                float expected = dry[ch];
                reference[ch].processMonoInPlace(&expected, 1);
                ASSERT_EQ(std::memcmp(&expected, &wet[ch], sizeof(float)), 0);
            }
            const float gain = eq.lastBandReductionDb(0, 0);
            changed |= gain != previousGain;
            previousGain = gain;
            ASSERT_EQ(eq.lastBandReductionDb(0, 1), 0);
        }
        EXPECT_EQ(changed, expectChanging);
        if (!expectChanging || leftGain != 0) {
            EXPECT_EQ(previousGain, leftGain);
        }
    };
    compare(kSampleRate, 0, false);
    band.thresholdDb = -60;
    eq.updateBands(&band, 1);
    compare(kSampleRate, band.depthDb, true);
    compare(kSampleRate, band.depthDb, false);

    band.depthDb = -40;
    band.q = 3;
    band.frequencyHz = 1200;
    eq.updateBands(&band, 1);
    compare(kSampleRate, 0, true);
    eq.prepare(44100.0, 256);
    compare(44100.0, 0, true);
}

TEST(DynamicBiquadEQTest, DynamicEqZeroScaleIsTransparentAfterWarmup) {
    constexpr std::size_t frames = 256;
    using Block = std::array<float, frames * 2>;
    const auto tone = [](int block) {
        Block samples{};
        for (std::size_t i = 0; i < frames; ++i) {
            const double phase = 2 * kPi * (block * frames + i) / 48;
            samples[2 * i] = static_cast<float>(0.5 * std::sin(phase));
            samples[2 * i + 1] = static_cast<float>(0.25 * std::cos(phase));
        }
        return samples;
    };
    dsp::DynamicBandConfig band{1000, 2, -35, 4, 2, 50, -12};
    dsp::DynamicBiquadEQ eq(kSampleRate, 2), continuous(kSampleRate, 2);
    eq.setBands(&band, 1);
    continuous.setBands(&band, 1);
    const auto process = [&](const Block &dry) {
        auto wet = dry;
        auto reference = dry;
        eq.processStereoInPlace(wet.data(), frames);
        continuous.processStereoInPlace(reference.data(), frames);
        for (std::size_t ch = 0; ch < 2; ++ch) {
            EXPECT_EQ(eq.lastBandDetectorDb(0, ch), continuous.lastBandDetectorDb(0, ch));
        }
        return wet;
    };
    for (int b = 0; b < 24; ++b) {
        process(tone(b));
    }
    ASSERT_LT(eq.lastBandReductionDb(0), 0);
    RecordProperty("warm_gain", std::to_string(eq.lastBandReductionDb(0)));
    band.reductionScale = 0;
    eq.updateBands(&band, 1);
    for (const auto &dry : {Block{}, tone(25)}) {
        const auto wet = process(dry);
        float error = 0;
        for (std::size_t i = 0; i < wet.size(); ++i) {
            error = std::max(error, std::abs(wet[i] - dry[i]));
        }
        const char *stage = dry[1] == 0 ? "silence" : "signal";
        RecordProperty(std::string(stage) + "_error", std::to_string(error));
        RecordProperty(std::string(stage) + "_detector",
                       std::to_string(eq.lastBandDetectorDb(0, 0)));
        EXPECT_EQ(error, 0);
        EXPECT_EQ(std::memcmp(wet.data(), dry.data(), sizeof(Block)), 0);
        EXPECT_EQ(eq.lastBandReductionDb(0, 0), 0);
        EXPECT_EQ(eq.lastBandReductionDb(0, 1), 0);
    }
    band.reductionScale = 1;
    eq.updateBands(&band, 1);
    const auto dry = tone(26);
    EXPECT_NE(process(dry), dry);
    EXPECT_EQ(eq.lastBandReductionDb(0), continuous.lastBandReductionDb(0));

    band.reductionScale = 0;
    const std::array bands{band, dsp::DynamicBandConfig{1000, 1, -35, 4, 2, 50, -8}};
    dsp::DynamicBiquadEQ isolated(kSampleRate, 2);
    isolated.setBands(&bands[1], 1);
    eq.updateBands(bands.data(), bands.size());
    auto wet = dry;
    auto expected = dry;
    eq.processStereoInPlace(wet.data(), frames);
    isolated.processStereoInPlace(expected.data(), frames);
    EXPECT_LT(eq.lastBandReductionDb(1), 0);
    EXPECT_EQ(wet, expected);
}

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
        const float raw = (detector - band.thresholdDb) * (1.0f / band.ratio - 1.0f);
        const float nominal = std::clamp(raw, band.depthDb, 0.0f);
        EXPECT_NEAR(gain, std::max(nominal * scale, band.depthDb), 0.01f);
        EXPECT_NEAR(pcmGain, gain, 0.15);

        band.depthDb = -1.0f;
        eq.updateBands(&band, 1);
        EXPECT_EQ(eq.lastBandDetectorDb(0, 0), detector);
        EXPECT_EQ(eq.lastBandReductionDb(0), gain);
        output = input;
        eq.processMonoInPlace(output.data(), frames);
        EXPECT_NEAR(eq.lastBandReductionDb(0), band.depthDb * scale, 0.01f);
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
