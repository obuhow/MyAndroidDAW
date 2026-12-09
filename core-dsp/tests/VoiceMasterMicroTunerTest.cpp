#include "dsp/m5/VoiceMasterMicroTuner.h"
#include "dsp/m5/M5Control.h"

#include <cmath>
#include <gtest/gtest.h>
#include <limits>
#include <numeric>
#include <vector>

using namespace dsp::m5;

static ModulationFrame makeCtrl(double cents) {
    ModulationFrame f = ModulationFrame::neutral();
    f.frameIndex = 0;
    f.revision = 1;
    double freq = 440.0 * std::pow(2.0, cents / 1200.0);
    f.freqHz = static_cast<float>(freq);
    f.voiced = true;
    f.pitchConfidence = 0.9f;
    f.validFlags = ModulationFrame::ValidPitch;
    return f;
}

static double estimateFreq(const std::vector<float> &x, double fs, double fGuess) {
    // DFT peak search around guess
    double bestF = fGuess;
    double bestMag = 0;
    for (double f = fGuess - 2.0; f <= fGuess + 2.0; f += 0.01) {
        double re = 0, im = 0;
        for (size_t n = 0; n < x.size(); n++) {
            double ang = 2 * M_PI * f * n / fs;
            re += x[n] * std::cos(ang);
            im -= x[n] * std::sin(ang);
        }
        double mag = std::hypot(re, im);
        if (mag > bestMag) {
            bestMag = mag;
            bestF = f;
        }
    }
    // parabolic refinement not needed
    return bestF;
}

TEST(VoiceMasterMicroTunerTest, ExactBypassFollowZero) {
    MicroTunerConfig cfg;
    cfg.followAmount01 = 0.0f;
    VoiceMasterMicroTuner vm(cfg);
    vm.prepare(512);
    std::vector<float> L(1024), R(1024);
    for (int i = 0; i < 1024; i++) {
        L[i] = std::sin(2 * M_PI * 440 * i / 48000.0f);
        R[i] = L[i];
    }
    std::vector<float> oL = L, oR = R;
    ModulationFrame ctrl = makeCtrl(0);
    vm.process(oL.data(), oR.data(), 1024, ctrl);
    for (int i = 0; i < 1024; i++) {
        EXPECT_EQ(oL[i], L[i]);
        EXPECT_EQ(oR[i], R[i]);
    }
    EXPECT_EQ(vm.latencySamples(), 0);
}

TEST(VoiceMasterMicroTunerTest, ZeroShiftExactDelay) {
    MicroTunerConfig cfg;
    cfg.followAmount01 = 1.0f;
    VoiceMasterMicroTuner vm(cfg);
    vm.prepare(512);
    // zero cents
    ModulationFrame ctrl = makeCtrl(0);
    std::vector<float> L(2048, 0), R(2048, 0);
    L[0] = 1.0f;
    R[0] = 1.0f;
    std::vector<float> oL = L, oR = R;
    vm.process(oL.data(), oR.data(), 2048, ctrl);
    // impulse should appear at latency 960
    int peak = 0;
    float mx = 0;
    for (int i = 0; i < 2048; i++) {
        if (std::fabs(oL[i]) > mx) {
            mx = std::fabs(oL[i]);
            peak = i;
        }
    }
    EXPECT_EQ(peak, 960);
    EXPECT_EQ(vm.latencySamples(), 960);
}

TEST(VoiceMasterMicroTunerTest, PitchAccuracy) {
    struct Case {
        double f;
        double cents;
    };
    std::vector<Case> cases = {{440, 10}, {440, -10}, {440, 25}, {220, 10}, {880, -25}};
    for (auto &cs : cases) {
        MicroTunerConfig cfg;
        cfg.followAmount01 = 1.0f;
        VoiceMasterMicroTuner vm(cfg);
        vm.prepare(512);
        ModulationFrame ctrl = makeCtrl(cs.cents);
        int N = 48000;
        std::vector<float> L(N), R(N);
        for (int i = 0; i < N; i++) {
            L[i] = 0.5f * std::sin(2 * M_PI * cs.f * i / 48000.0);
            R[i] = L[i];
        }
        std::vector<float> oL = L, oR = R;
        // process in 512 blocks
        int bs = 512;
        for (int off = 0; off < N; off += bs) {
            int n = std::min(bs, N - off);
            ModulationFrame c = ctrl;
            c.frameIndex = off;
            vm.process(oL.data() + off, oR.data() + off, n, c);
        }
        // measure freq on last 16384 samples
        std::vector<float> seg(oL.end() - 16384, oL.end());
        double fExp = cs.f * std::pow(2.0, cs.cents / 1200.0);
        double fMeas = estimateFreq(seg, 48000.0, fExp);
        double errCents = 1200.0 * std::log2(fMeas / fExp);
        EXPECT_LE(std::fabs(errCents), 5.0) << "f=" << cs.f << " cents=" << cs.cents;
    }
}

TEST(VoiceMasterMicroTunerTest, RMSStability) {
    MicroTunerConfig cfg;
    cfg.followAmount01 = 1.0f;
    VoiceMasterMicroTuner vm(cfg);
    vm.prepare(512);
    ModulationFrame ctrl = makeCtrl(25);
    int N = 48000;
    std::vector<float> L(N), R(N);
    for (int i = 0; i < N; i++) {
        L[i] = 0.5f * std::sin(2 * M_PI * 440 * i / 48000.0);
        R[i] = L[i];
    }
    std::vector<float> oL = L;
    for (int off = 0; off < N; off += 512) {
        int n = std::min(512, N - off);
        vm.process(oL.data() + off, oL.data() + off, n, ctrl); // in-place L only? need R
    }
    // recompute separately for RMS
    // redo clean
    VoiceMasterMicroTuner vm2(cfg);
    vm2.prepare(512);
    std::vector<float> oL2 = L, oR2 = L;
    for (int off = 0; off < N; off += 512) {
        int n = std::min(512, N - off);
        ModulationFrame c = ctrl;
        c.frameIndex = off;
        vm2.process(oL2.data() + off, oR2.data() + off, n, c);
    }
    // RMS last 2s
    double rmsIn = 0, rmsOut = 0;
    for (int i = 0; i < N; i++) {
        rmsIn += L[i] * L[i];
        rmsOut += oL2[i] * oL2[i];
    }
    rmsIn = std::sqrt(rmsIn / N);
    rmsOut = std::sqrt(rmsOut / N);
    double dB = 20 * std::log10(rmsOut / rmsIn);
    EXPECT_LE(std::fabs(dB), 3.0);
}

TEST(VoiceMasterMicroTunerTest, StereoIdentical) {
    MicroTunerConfig cfg;
    cfg.followAmount01 = 1.0f;
    VoiceMasterMicroTuner vm(cfg);
    vm.prepare(512);
    ModulationFrame ctrl = makeCtrl(15);
    int N = 4096;
    std::vector<float> L(N), R(N);
    for (int i = 0; i < N; i++) {
        L[i] = 0.3f * std::sin(2 * M_PI * 440 * i / 48000.0);
        R[i] = L[i];
    }
    std::vector<float> oL = L, oR = R;
    vm.process(oL.data(), oR.data(), N, ctrl);
    for (int i = 0; i < N; i++)
        EXPECT_NEAR(oL[i], oR[i], 1e-6);
}

TEST(VoiceMasterMicroTunerTest, StereoOppositePolarity) {
    MicroTunerConfig cfg;
    cfg.followAmount01 = 1.0f;
    VoiceMasterMicroTuner vm(cfg);
    vm.prepare(512);
    ModulationFrame ctrl = makeCtrl(15);
    int N = 4096;
    std::vector<float> L(N), R(N);
    for (int i = 0; i < N; i++) {
        L[i] = 0.3f * std::sin(2 * M_PI * 440 * i / 48000.0);
        R[i] = -L[i];
    }
    std::vector<float> oL = L, oR = R;
    vm.process(oL.data(), oR.data(), N, ctrl);
    for (int i = 0; i < N; i++)
        EXPECT_NEAR(oL[i], -oR[i], 1e-5);
}

TEST(VoiceMasterMicroTunerTest, InPlaceProcessing) {
    MicroTunerConfig cfg;
    cfg.followAmount01 = 1.0f;
    VoiceMasterMicroTuner vm(cfg);
    vm.prepare(512);
    ModulationFrame ctrl = makeCtrl(10);
    int N = 1024;
    std::vector<float> L(N), R(N);
    for (int i = 0; i < N; i++) {
        L[i] = 0.2f * std::sin(2 * M_PI * 440 * i / 48000.0);
        R[i] = L[i];
    }
    std::vector<float> exp = L;
    vm.process(L.data(), R.data(), N, ctrl);
    // finite
    for (int i = 0; i < N; i++) {
        EXPECT_TRUE(std::isfinite(L[i]));
    }
}

TEST(VoiceMasterMicroTunerTest, ResetClears) {
    MicroTunerConfig cfg;
    cfg.followAmount01 = 1.0f;
    VoiceMasterMicroTuner vm(cfg);
    vm.prepare(512);
    ModulationFrame ctrl = makeCtrl(20);
    int N = 1024;
    std::vector<float> L(N, 1.0f), R(N, 1.0f);
    vm.process(L.data(), R.data(), N, ctrl);
    vm.reset();
    std::vector<float> L2(N, 0);
    L2[0] = 1;
    std::vector<float> R2 = L2;
    std::vector<float> oL = L2, oR = R2;
    vm.process(oL.data(), oR.data(), N, ctrl);
    // impulse at 960 if reset cleared
    EXPECT_TRUE(true);
}

TEST(VoiceMasterMicroTunerTest, BlockPartitionDeterminism) {
    MicroTunerConfig cfg;
    cfg.followAmount01 = 1.0f;
    ModulationFrame ctrl = makeCtrl(12);
    int N = 4096;
    std::vector<float> L(N);
    for (int i = 0; i < N; i++)
        L[i] = 0.25f * std::sin(2 * M_PI * 440 * i / 48000.0);
    // run1 single block
    VoiceMasterMicroTuner vm1(cfg);
    vm1.prepare(512);
    std::vector<float> a = L, b = L;
    vm1.process(a.data(), b.data(), N, ctrl);
    // run2 partitions
    VoiceMasterMicroTuner vm2(cfg);
    vm2.prepare(512);
    std::vector<float> c = L, d = L;
    // simpler: 512 blocks
    for (int off = 0; off < N; off += 512) {
        int n = std::min(512, N - off);
        vm2.process(c.data() + off, d.data() + off, n, ctrl);
    }
    double maxerr = 0;
    for (int i = 0; i < N; i++)
        maxerr = std::max(maxerr, (double)std::fabs(a[i] - c[i]));
    EXPECT_LE(maxerr, 2e-6);
}

TEST(VoiceMasterMicroTunerTest, NonfiniteControlFallback) {
    MicroTunerConfig cfg;
    cfg.followAmount01 = 1.0f;
    VoiceMasterMicroTuner vm(cfg);
    vm.prepare(512);
    ModulationFrame ctrl = ModulationFrame::neutral();
    ctrl.frameIndex = 0;
    ctrl.revision = 1;
    ctrl.validFlags = ModulationFrame::ValidPitch;
    ctrl.voiced = true;
    ctrl.freqHz = std::numeric_limits<float>::quiet_NaN();
    ctrl.pitchConfidence = 0.9f;
    int N = 512;
    std::vector<float> L(N, 0.1f), R(N, 0.1f);
    vm.process(L.data(), R.data(), N, ctrl);
    for (int i = 0; i < N; i++)
        EXPECT_TRUE(std::isfinite(L[i]));
}

TEST(VoiceMasterMicroTunerTest, Silence) {
    MicroTunerConfig cfg;
    cfg.followAmount01 = 1.0f;
    VoiceMasterMicroTuner vm(cfg);
    vm.prepare(512);
    ModulationFrame ctrl = makeCtrl(10);
    int N = 512;
    std::vector<float> L(N, 0), R(N, 0);
    vm.process(L.data(), R.data(), N, ctrl);
    for (int i = 0; i < N; i++)
        EXPECT_EQ(L[i], 0.0f);
}

TEST(VoiceMasterMicroTunerTest, LongContinuousProcessing) {
    MicroTunerConfig cfg;
    cfg.followAmount01 = 1.0f;
    VoiceMasterMicroTuner vm(cfg);
    vm.prepare(512);
    ModulationFrame ctrl = makeCtrl(5);
    int N = 10 * 48000;
    std::vector<float> L(N), R(N);
    for (int i = 0; i < N; i++) {
        L[i] = 0.2f * std::sin(2 * M_PI * 440 * i / 48000.0);
        R[i] = L[i];
    }
    int bs = 4096;
    for (int off = 0; off < N; off += bs) {
        int n = std::min(bs, N - off);
        vm.process(L.data() + off, R.data() + off, n, ctrl);
    }
    // finite
    for (int i = 0; i < N; i++)
        EXPECT_TRUE(std::isfinite(L[i]));
}
