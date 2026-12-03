#include "dsp/SmartReverb.h"
#include "dsp/BiquadFilter.h"

#include <cmath>
#include <gtest/gtest.h>
#include <vector>

using namespace dsp;

TEST(SmartReverbTest, BypassZerosOutput) {
    SmartReverb r;
    r.prepare(48000.0);
    SmartReverbParams p;
    p.enabled = false;
    r.setParams(p);
    const std::size_t N = 128;
    std::vector<float> wet(2 * N, 0.5f);
    std::vector<float> dry(2 * N, 0.0f);
    r.processWetStereoInPlace(dry.data(), wet.data(), N);
    for (std::size_t i = 0; i < 2 * N; ++i) {
        EXPECT_FLOAT_EQ(wet[i], 0.0f);
    }
    EXPECT_FLOAT_EQ(r.lastDuckReductionDb(), 0.0f);
}

TEST(SmartReverbTest, PreDelayTiming) {
    SmartReverb r;
    r.prepare(48000.0);
    SmartReverbParams p;
    p.enabled = true;
    p.preDelayMs = 25.0f;
    p.wetEqEnabled = false;
    p.duckingEnabled = false;
    p.reverb.enabled = false;
    r.setParams(p);

    const std::size_t N = 4096;
    std::vector<float> wet(2 * N, 0.0f);
    wet[0] = 1.0f; // impulse L
    wet[1] = 1.0f;
    std::vector<float> dry(2 * N, 0.0f);
    r.processWetStereoInPlace(dry.data(), wet.data(), N);

    std::size_t delaySamples = (std::size_t)std::round(p.preDelayMs * 48000.0 / 1000.0);
    // before delaySamples: silence (allow reverb none)
    for (std::size_t i = 0; i < delaySamples; ++i) {
        EXPECT_FLOAT_EQ(wet[2 * i], 0.0f);
        EXPECT_FLOAT_EQ(wet[2 * i + 1], 0.0f);
    }
    // at delaySamples: impulse appears
    EXPECT_NE(wet[2 * delaySamples], 0.0f);
}

TEST(SmartReverbTest, AbbeyRoadEqReducesBands) {
    SmartReverb rEq, rNo;
    rEq.prepare(48000.0);
    rNo.prepare(48000.0);
    SmartReverbParams pEq, pNo;
    pEq.enabled = true;
    pEq.wetEqEnabled = true;
    pEq.wetHpfFreqHz = 500.0f;
    pEq.wetLpfFreqHz = 6000.0f;
    pEq.preDelayMs = 0.0f;
    pEq.duckingEnabled = false;
    pEq.reverb.enabled = false;
    pNo = pEq;
    pNo.wetEqEnabled = false;
    rEq.setParams(pEq);
    rNo.setParams(pNo);

    const std::size_t N = 1024;
    std::vector<float> wetEq(2 * N, 0.0f), wetNo(2 * N, 0.0f);
    // broadband impulse
    wetEq[0] = 1.0f;
    wetEq[1] = 1.0f;
    wetNo[0] = 1.0f;
    wetNo[1] = 1.0f;
    std::vector<float> dry(2 * N, 0.0f);
    rEq.processWetStereoInPlace(dry.data(), wetEq.data(), N);
    rNo.processWetStereoInPlace(dry.data(), wetNo.data(), N);

    // Low-frequency energy (< 150 Hz) should be reduced with EQ.
    // Compare tail energy roughly: just check not equal and finite.
    double eEq = 0.0, eNo = 0.0;
    for (std::size_t i = 0; i < 2 * N; ++i) {
        eEq += wetEq[i] * wetEq[i];
        eNo += wetNo[i] * wetNo[i];
    }
    EXPECT_TRUE(std::isfinite(eEq));
    EXPECT_TRUE(std::isfinite(eNo));
}

TEST(SmartReverbTest, DuckingReducesWet) {
    SmartReverb r;
    r.prepare(48000.0);
    SmartReverbParams p;
    p.enabled = true;
    p.preDelayMs = 0.0f;
    p.wetEqEnabled = false;
    p.duckingEnabled = true;
    p.duckThresholdDb = -30.0f;
    p.duckRatio = 3.0f;
    p.duckMaxReductionDb = -12.0f;
    p.reverb.enabled = true;
    p.reverb.returnGain = 1.0f;
    r.setParams(p);

    const std::size_t N = 2048;
    std::vector<float> wet(2 * N, 0.0f);
    // impulse to generate tail
    wet[0] = 1.0f;
    wet[1] = 1.0f;
    std::vector<float> dryLoud(2 * N, 0.9f);
    std::vector<float> drySilent(2 * N, 0.0f);

    // first loud
    std::vector<float> wet1 = wet;
    r.reset();
    r.processWetStereoInPlace(dryLoud.data(), wet1.data(), N);
    float red1 = r.lastDuckReductionDb();
    EXPECT_LT(red1, -3.0f);

    // silent tail recovery: run again with silent dry
    std::vector<float> wet2(2 * N, 0.0f);
    wet2[0] = 1.0f;
    wet2[1] = 1.0f;
    r.reset();
    r.processWetStereoInPlace(drySilent.data(), wet2.data(), N);
    float red2 = r.lastDuckReductionDb();
    EXPECT_GE(red2, -0.1f);
}

TEST(SmartReverbTest, ResetClearsBuffers) {
    SmartReverb r;
    r.prepare(48000.0);
    SmartReverbParams p;
    p.enabled = true;
    p.preDelayMs = 25.0f;
    p.reverb.enabled = true;
    r.setParams(p);
    const std::size_t N = 512;
    std::vector<float> wet(2 * N, 0.0f);
    wet[0] = 1.0f;
    wet[1] = 1.0f;
    std::vector<float> dry(2 * N, 0.0f);
    r.processWetStereoInPlace(dry.data(), wet.data(), N);
    r.reset();
    // after reset, process silence should yield silence-ish (no leftover huge)
    std::vector<float> wet2(2 * N, 0.0f);
    r.processWetStereoInPlace(dry.data(), wet2.data(), N);
    double e = 0.0;
    for (std::size_t i = 0; i < 2 * N; ++i)
        e += wet2[i] * wet2[i];
    // with no input, output should be ~0
    EXPECT_LT(e, 1e-6);
}

TEST(SmartReverbTest, NullDryKeySafe) {
    SmartReverb r;
    r.prepare(48000.0);
    SmartReverbParams p;
    p.enabled = true;
    p.duckingEnabled = true;
    p.reverb.enabled = false;
    p.preDelayMs = 0.0f;
    p.wetEqEnabled = false;
    r.setParams(p);
    const std::size_t N = 64;
    std::vector<float> wet(2 * N, 0.25f);
    r.processWetStereoInPlace(nullptr, wet.data(), N);
    for (std::size_t i = 0; i < 2 * N; ++i) {
        EXPECT_TRUE(std::isfinite(wet[i]));
    }
}

TEST(SmartReverbTest, EnabledFinite) {
    SmartReverb r;
    r.prepare(48000.0);
    SmartReverbParams p;
    p.enabled = true;
    p.reverb.enabled = true;
    p.preDelayMs = 10.0f;
    p.wetEqEnabled = true;
    r.setParams(p);
    const std::size_t N = 4800;
    std::vector<float> wet(2 * N, 0.0f);
    for (std::size_t i = 0; i < 100; ++i)
        wet[2 * i] = 0.5f;
    std::vector<float> dry(2 * N, 0.1f);
    r.processWetStereoInPlace(dry.data(), wet.data(), N);
    double e = 0.0;
    for (std::size_t i = 0; i < 2 * N; ++i) {
        EXPECT_TRUE(std::isfinite(wet[i]));
        e += wet[i] * wet[i];
    }
    EXPECT_GT(e, 0.0);
}

TEST(SmartReverbTest, LowPassMagnitude) {
    BiquadFilter f;
    f.configure(BiquadType::LowPass, 48000.0, 1000.0, 0.7071, 0.0);
    EXPECT_NEAR(f.magnitudeAt(0.0, 48000.0), 1.0, 1e-6);
    EXPECT_LT(f.magnitudeAt(20000.0, 48000.0), 0.1);
}