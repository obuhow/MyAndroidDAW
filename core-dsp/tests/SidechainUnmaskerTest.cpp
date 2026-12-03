#include "dsp/SidechainUnmasker.h"
#include "dsp/BiquadFilter.h"
#include "dsp/FftAnalyzer.h"

#include <cmath>
#include <gtest/gtest.h>
#include <vector>

using namespace dsp;

TEST(SidechainUnmaskerTest, BuildStaticCarveFromFormants) {
    FftAnalyzer::ProblemZones zones;
    zones.formantPeaks = {{750.0f, -10.0f}, {1300.0f, -12.0f}, {2600.0f, -15.0f}};
    auto bands = buildStaticCarveFromFormants(zones);
    EXPECT_EQ(bands.size(), 3u);
    for (const auto &b : bands) {
        EXPECT_GE(b.frequencyHz, 200.0f);
        EXPECT_LE(b.frequencyHz, 8000.0f);
    }
    // within ±50 Hz of reference
    EXPECT_NEAR(bands[0].frequencyHz, 750.0f, 50.0f);
    EXPECT_NEAR(bands[1].frequencyHz, 1300.0f, 50.0f);
    EXPECT_NEAR(bands[2].frequencyHz, 2600.0f, 50.0f);
}

TEST(SidechainUnmaskerTest, BuildStaticCarveEmpty) {
    FftAnalyzer::ProblemZones zones;
    auto bands = buildStaticCarveFromFormants(zones);
    EXPECT_TRUE(bands.empty());
}

TEST(SidechainUnmaskerTest, StaticCarveAttenuatesTargetFrequency) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<StaticCarveBand> bands;
    StaticCarveBand b;
    b.frequencyHz = 1000.0f;
    b.gainDb = -3.0f;
    b.q = 3.0f;
    b.isActive = true;
    bands.push_back(b);
    um.setStaticBands(bands);
    um.setMode(UnmaskingMode::StaticCarve);

    const std::size_t N = 4096;
    std::vector<float> synth(2 * N, 0.0f);
    // sine at 1000 Hz
    for (std::size_t i = 0; i < N; ++i) {
        float s = std::sin(2.0f * 3.14159265f * 1000.0f * (float)i / 48000.0f);
        synth[2 * i] = s;
        synth[2 * i + 1] = s;
    }
    std::vector<float> orig = synth;
    um.processStereoInPlace(nullptr, synth.data(), N);

    // compute RMS
    double rmsOrig = 0.0, rmsProc = 0.0;
    for (std::size_t i = 0; i < N; ++i) {
        rmsOrig += orig[2 * i] * orig[2 * i];
        rmsProc += synth[2 * i] * synth[2 * i];
    }
    rmsOrig = std::sqrt(rmsOrig / N);
    rmsProc = std::sqrt(rmsProc / N);
    // attenuation ~ -3 dB => factor ~0.708
    float ratioDb = 20.0f * std::log10((float)(rmsProc / rmsOrig));
    EXPECT_NEAR(ratioDb, -3.0f, 0.5f);
}

TEST(SidechainUnmaskerTest, VocalKeyUnchanged) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<SidechainBandConfig> bands;
    SidechainBandConfig c;
    c.frequencyHz = 1000.0f;
    c.isActive = true;
    bands.push_back(c);
    um.setSidechainBands(bands);
    um.setMode(UnmaskingMode::SidechainDynamic);

    const std::size_t N = 256;
    std::vector<float> vocal(2 * N);
    std::vector<float> synth(2 * N, 0.5f);
    for (std::size_t i = 0; i < N; ++i) {
        vocal[2 * i] = 0.8f * std::sin(2.0f * 3.14159265f * 1000.0f * (float)i / 48000.0f);
        vocal[2 * i + 1] = vocal[2 * i];
    }
    std::vector<float> vocalCopy = vocal;
    um.processStereoInPlace(vocal.data(), synth.data(), N);
    for (std::size_t i = 0; i < 2 * N; ++i) {
        EXPECT_FLOAT_EQ(vocal[i], vocalCopy[i]);
    }
}

TEST(SidechainUnmaskerTest, SidechainReductionWhenLoud) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<SidechainBandConfig> bands;
    SidechainBandConfig c;
    c.frequencyHz = 1000.0f;
    c.thresholdDb = -30.0f;
    c.ratio = 3.0f;
    c.maxReductionDb = -6.0f;
    c.isActive = true;
    bands.push_back(c);
    um.setSidechainBands(bands);
    um.setMode(UnmaskingMode::SidechainDynamic);

    const std::size_t N = 512;
    std::vector<float> vocal(2 * N);
    std::vector<float> synth(2 * N, 0.3f);
    for (std::size_t i = 0; i < N; ++i) {
        vocal[2 * i] = 0.9f;
        vocal[2 * i + 1] = 0.9f;
    }
    um.processStereoInPlace(vocal.data(), synth.data(), N);
    EXPECT_LT(um.lastBandReductionDb(0), -1.0f);
    // not deeper than max
    EXPECT_GE(um.lastBandReductionDb(0), -6.0f - 1e-4f);
}

TEST(SidechainUnmaskerTest, SidechainReturnsToZeroWhenSilent) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<SidechainBandConfig> bands;
    SidechainBandConfig c;
    c.frequencyHz = 1000.0f;
    c.thresholdDb = -30.0f;
    c.ratio = 3.0f;
    c.maxReductionDb = -6.0f;
    c.isActive = true;
    bands.push_back(c);
    um.setSidechainBands(bands);
    um.setMode(UnmaskingMode::SidechainDynamic);

    const std::size_t N = 256;
    std::vector<float> vocal(2 * N, 0.0f);
    std::vector<float> synth(2 * N, 0.3f);
    um.processStereoInPlace(vocal.data(), synth.data(), N);
    EXPECT_FLOAT_EQ(um.lastBandReductionDb(0), 0.0f);
}

TEST(SidechainUnmaskerTest, OffBitExactPassthrough) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    const std::size_t N = 128;
    std::vector<float> synth(2 * N);
    for (std::size_t i = 0; i < 2 * N; ++i) {
        synth[i] = 0.25f * (float)(i % 7) - 0.5f;
    }
    std::vector<float> copy = synth;
    um.processStereoInPlace(nullptr, synth.data(), N);
    for (std::size_t i = 0; i < 2 * N; ++i) {
        EXPECT_FLOAT_EQ(synth[i], copy[i]);
    }
    EXPECT_FLOAT_EQ(um.lastBandReductionDb(0), 0.0f);
}

TEST(SidechainUnmaskerTest, MonoPath) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<SidechainBandConfig> bands;
    SidechainBandConfig c;
    c.frequencyHz = 1000.0f;
    c.thresholdDb = -30.0f;
    c.isActive = true;
    bands.push_back(c);
    um.setSidechainBands(bands);
    um.setMode(UnmaskingMode::SidechainDynamic);

    const std::size_t N = 256;
    std::vector<float> vocal(N, 0.9f);
    std::vector<float> synth(N, 0.3f);
    um.processMonoInPlace(vocal.data(), synth.data(), N);
    EXPECT_LT(um.lastBandReductionDb(0), 0.0f);
    // silent: envelope decays; process enough frames to release
    std::vector<float> vocal2(N, 0.0f);
    std::vector<float> synth2(N, 0.3f);
    for (int k = 0; k < 200; ++k) {
        um.processMonoInPlace(vocal2.data(), synth2.data(), N);
    }
    EXPECT_FLOAT_EQ(um.lastBandReductionDb(0), 0.0f);
}

TEST(SidechainUnmaskerTest, ModeSwitchNoNan) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<SidechainBandConfig> bands;
    SidechainBandConfig c;
    c.frequencyHz = 1000.0f;
    c.isActive = true;
    bands.push_back(c);
    um.setSidechainBands(bands);
    const std::size_t N = 64;
    std::vector<float> synth(2 * N, 0.1f);
    um.setMode(UnmaskingMode::Off);
    um.processStereoInPlace(nullptr, synth.data(), N);
    um.setMode(UnmaskingMode::StaticCarve);
    um.processStereoInPlace(nullptr, synth.data(), N);
    um.setMode(UnmaskingMode::SidechainDynamic);
    std::vector<float> vocal(2 * N, 0.5f);
    um.processStereoInPlace(vocal.data(), synth.data(), N);
    for (std::size_t i = 0; i < 2 * N; ++i) {
        EXPECT_TRUE(std::isfinite(synth[i]));
    }
}

TEST(SidechainUnmaskerTest, LongSilenceNoDenormals) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<SidechainBandConfig> bands;
    SidechainBandConfig c;
    c.frequencyHz = 1000.0f;
    c.isActive = true;
    bands.push_back(c);
    um.setSidechainBands(bands);
    um.setMode(UnmaskingMode::SidechainDynamic);
    const std::size_t N = 1024;
    std::vector<float> vocal(2 * N, 0.0f);
    std::vector<float> synth(2 * N, 0.0f);
    for (int k = 0; k < 10; ++k) {
        um.processStereoInPlace(vocal.data(), synth.data(), N);
    }
    for (std::size_t i = 0; i < 2 * N; ++i) {
        EXPECT_TRUE(std::isfinite(synth[i]));
        EXPECT_TRUE(std::fabs(synth[i]) == 0.0f || std::fabs(synth[i]) >= 1e-20f);
    }
}

TEST(SidechainUnmaskerTest, TimingFastAttackSlower) {
    // fast attack should reduce more on first block than slow
    SidechainUnmasker fast, slow;
    fast.prepare(48000.0);
    slow.prepare(48000.0);
    std::vector<SidechainBandConfig> bf, bs;
    SidechainBandConfig cf, cs;
    cf.frequencyHz = 1000.0f;
    cf.attackMs = 0.5f;
    cf.releaseMs = 50.0f;
    cf.thresholdDb = -40.0f;
    cf.isActive = true;
    cs.frequencyHz = 1000.0f;
    cs.attackMs = 200.0f;
    cs.releaseMs = 50.0f;
    cs.thresholdDb = -40.0f;
    cs.isActive = true;
    bf.push_back(cf);
    bs.push_back(cs);
    fast.setSidechainBands(bf);
    slow.setSidechainBands(bs);
    fast.setMode(UnmaskingMode::SidechainDynamic);
    slow.setMode(UnmaskingMode::SidechainDynamic);

    const std::size_t N = 64;
    std::vector<float> vocal(2 * N, 0.9f);
    std::vector<float> synthF(2 * N, 0.3f), synthS(2 * N, 0.3f);
    fast.processStereoInPlace(vocal.data(), synthF.data(), N);
    slow.processStereoInPlace(vocal.data(), synthS.data(), N);
    // fast should have more reduction magnitude
    EXPECT_LE(fast.lastBandReductionDb(0), slow.lastBandReductionDb(0));
}

TEST(SidechainUnmaskerTest, BuildSidechainBandsFromFormants) {
    FftAnalyzer::ProblemZones zones;
    zones.formantPeaks = {{750.0f, -10.0f}, {1300.0f, -12.0f}};
    auto bands = buildSidechainBandsFromFormants(zones);
    EXPECT_EQ(bands.size(), 2u);
}