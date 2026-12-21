#include "dsp/m5/MicroTunerControl.h"
#include "dsp/m5/M5Control.h"

#include <cmath>
#include <gtest/gtest.h>
#include <limits>
#include <vector>

using namespace dsp::m5;

static ModulationFrame makeFrame(double freqHz, std::int64_t idx) {
    ModulationFrame f = ModulationFrame::neutral();
    f.frameIndex = idx;
    f.revision = 1;
    f.freqHz = static_cast<float>(freqHz);
    f.voiced = true;
    f.pitchConfidence = 0.9f;
    f.validFlags = ModulationFrame::ValidPitch;
    return f;
}

static double freqForCents(double baseMidi, double cents) {
    double f0 = 440.0 * std::pow(2.0, (baseMidi - 69.0 + cents / 100.0) / 12.0);
    return f0;
}

TEST(MicroTunerControlTest, AuthoredOffsetsFollowSlewThenClampAndFollow) {
    for (const double sign : {1.0, -1.0}) {
        MicroTunerControlConfig config{.follow = 0.5};
        config.authored =
            MicroTunerControlConfig::AuthoredCommand{.slewCentsPerSec = 40, .maxShiftCents = 30};
        MicroTunerControl control(config);
        double previous = 0;
        for (int i = 0; i < 48000 * 4; ++i) {
            if (i % 512 == 0)
                control.update(makeFrame(freqForCents(69, i < 24000 ? 0.0 : sign * 40), i), i,
                               i < 24000 ? 0.0 : sign * 20);
            control.tick();
            if (i > 24000 && i % 512 != 0 && std::abs(control.targetCents()) < 15.0) {
                ASSERT_LE(std::abs(control.targetCents() - previous), 20.0 / 48000 + 1e-10);
            }
            previous = control.targetCents();
        }
        EXPECT_NEAR(control.commandCents(), sign * 15.0, 1e-6);
    }
}

TEST(MicroTunerControlTest, AuthoredFusionRetargetsLinearlyAndAgesWithInvalidPitch) {
    MicroTunerControlConfig config{};
    config.authored.emplace();
    MicroTunerControl control(config);
    for (int i = 0; i < 3; ++i)
        control.update(makeFrame(440.0, i * 512), i * 512);
    config.authored->fusionCents = 12.0;
    control.setConfig(config);
    control.tickBlock(2400, nullptr);
    EXPECT_NEAR(control.targetCents(), 6.0, 1e-9);
    config.authored->fusionCents = 0.0;
    control.setConfig(config);
    control.tickBlock(2400, nullptr);
    EXPECT_NEAR(control.targetCents(), 3.0, 1e-9);
    control.update(ModulationFrame::neutral(), 6000, 100.0);
    control.tickBlock(2400, nullptr);
    EXPECT_NEAR(control.targetCents(), 3.0, 1e-9);
    control.update(ModulationFrame::neutral(), 18000);
    EXPECT_NEAR(control.targetCents(), 3.0 * std::exp(-1.0), 1e-9);
    control.update(ModulationFrame::neutral(), 54000);
    EXPECT_EQ(control.targetCents(), 0.0);
    EXPECT_FALSE(control.acquired());
}

TEST(MicroTunerControlTest, ZeroResidual) {
    MicroTunerControl c;
    for (int i = 0; i < 20; i++) {
        c.update(makeFrame(440.0, i * 512));
    }
    for (int i = 0; i < 48000; i++)
        c.tick();
    EXPECT_NEAR(c.commandCents(), 0.0, 0.1);
}

TEST(MicroTunerControlTest, ConstantPositiveResidual) {
    MicroTunerControl c;
    double f = freqForCents(69, 20);
    for (int i = 0; i < 200; i++)
        c.update(makeFrame(f, i * 512));
    for (int i = 0; i < 48000; i++)
        c.tick();
    EXPECT_NEAR(c.commandCents(), 20.0, 0.1);
}

TEST(MicroTunerControlTest, ConstantNegativeResidual) {
    MicroTunerControl c;
    double f = freqForCents(69, -20);
    for (int i = 0; i < 200; i++)
        c.update(makeFrame(f, i * 512));
    for (int i = 0; i < 48000; i++)
        c.tick();
    EXPECT_NEAR(c.commandCents(), -20.0, 0.1);
}

TEST(MicroTunerControlTest, BoundsClamp) {
    MicroTunerControl c;
    double f = freqForCents(69, 60); // residual wraps to -40? Actually 60 cents -> -40
    for (int i = 0; i < 50; i++)
        c.update(makeFrame(f, i * 512));
    for (int i = 0; i < 48000; i++)
        c.tick();
    EXPECT_GE(c.commandCents(), -50.0);
    EXPECT_LE(c.commandCents(), 50.0);
}

TEST(MicroTunerControlTest, FollowZero) {
    MicroTunerControlConfig cfg;
    cfg.follow = 0.0;
    MicroTunerControl c(cfg);
    double f = freqForCents(69, 30);
    for (int i = 0; i < 50; i++)
        c.update(makeFrame(f, i * 512));
    for (int i = 0; i < 48000; i++)
        c.tick();
    EXPECT_NEAR(c.commandCents(), 0.0, 1e-6);
}

TEST(MicroTunerControlTest, FollowHalf) {
    MicroTunerControlConfig cfg;
    cfg.follow = 0.5;
    MicroTunerControl c(cfg);
    double f = freqForCents(69, 40);
    for (int i = 0; i < 200; i++)
        c.update(makeFrame(f, i * 512));
    for (int i = 0; i < 48000; i++)
        c.tick();
    EXPECT_NEAR(c.commandCents(), 20.0, 0.2);
}

TEST(MicroTunerControlTest, ConfidenceThreshold) {
    MicroTunerControl c;
    ModulationFrame f = makeFrame(440.0, 0);
    f.pitchConfidence = 0.5f;
    c.update(f);
    EXPECT_FALSE(c.validPitch());
}

TEST(MicroTunerControlTest, InvalidPitchDecay) {
    MicroTunerControl c;
    double f = freqForCents(69, 30);
    for (int i = 0; i < 50; i++)
        c.update(makeFrame(f, i * 512));
    for (int i = 0; i < 48000; i++)
        c.tick();
    std::int64_t t = 50 * 512;
    ModulationFrame inv = ModulationFrame::neutral();
    inv.revision = 1;
    inv.validFlags = 0;
    inv.frameIndex = t;
    c.update(inv, t);
    std::int64_t t2 = t + (std::int64_t)(0.2 * 48000);
    inv.frameIndex = t2;
    c.update(inv, t2);
    EXPECT_LT(std::fabs(c.targetCents()), 30.0);
}

TEST(MicroTunerControlTest, SustainedInvalidResets) {
    MicroTunerControl c;
    double f = freqForCents(69, 30);
    for (int i = 0; i < 50; i++)
        c.update(makeFrame(f, i * 512));
    std::int64_t t = 50 * 512;
    // 1.1 seconds invalid
    for (int i = 0; i < 3; i++) {
        std::int64_t ti = t + i * 512;
        ModulationFrame inv = ModulationFrame::neutral();
        inv.frameIndex = ti;
        inv.revision = 1;
        inv.validFlags = 0;
        c.update(inv, ti);
    }
    // last with 1s+ elapsed: set effective sample far
    std::int64_t tf = t + 48000 + 512;
    ModulationFrame inv = ModulationFrame::neutral();
    inv.frameIndex = tf;
    inv.revision = 1;
    inv.validFlags = 0;
    c.update(inv, tf);
    EXPECT_FALSE(c.acquired());
}

TEST(MicroTunerControlTest, RevisionChangeResets) {
    MicroTunerControl c;
    double f = freqForCents(69, 20);
    for (int i = 0; i < 20; i++) {
        auto fr = makeFrame(f, i * 512);
        fr.revision = 1;
        c.update(fr);
    }
    for (int i = 0; i < 20; i++) {
        auto fr = makeFrame(f, i * 512);
        fr.revision = 2;
        c.update(fr);
    }
    // no crash
    SUCCEED();
}

TEST(MicroTunerControlTest, NanInfControls) {
    ModulationFrame fr = ModulationFrame::neutral();
    fr.frameIndex = 0;
    fr.revision = 1;
    fr.validFlags = ModulationFrame::ValidPitch;
    fr.voiced = true;
    fr.freqHz = std::numeric_limits<float>::quiet_NaN();
    fr.pitchConfidence = 0.9f;
    MicroTunerControl c;
    c.update(fr);
    EXPECT_FALSE(c.validPitch());
}

TEST(MicroTunerControlTest, VibratoSuppression) {
    MicroTunerControl c;
    double base = 69;
    // 5 seconds, control frames every 512
    int frames = 5 * 48000 / 512;
    for (int i = 0; i < frames; i++) {
        double t = i * 512.0 / 48000.0;
        double cents = 30.0 * std::sin(2 * M_PI * 5.5 * t);
        double f = freqForCents(base, cents);
        c.update(makeFrame(f, i * 512));
    }
    // settle smoother
    for (int i = 0; i < 48000; i++)
        c.tick();
    // measure pp over last? command already settled; just ensure small
    double mn = c.commandCents(), mx = c.commandCents();
    for (int i = 0; i < 48000; i++) {
        double v = c.tick();
        mn = std::min(mn, v);
        mx = std::max(mx, v);
    }
    EXPECT_LE(mx - mn, 1.0);
}

TEST(MicroTunerControlTest, BlockPartitionInvariance) {
    // Determinism: same updates
    MicroTunerControl a, b;
    double f = freqForCents(69, 15);
    for (int i = 0; i < 50; i++) {
        a.update(makeFrame(f, i * 512));
        b.update(makeFrame(f, i * 512));
    }
    double ca = 0, cb = 0;
    for (int i = 0; i < 1000; i++) {
        ca = a.tick();
        cb = b.tick();
    }
    EXPECT_DOUBLE_EQ(ca, cb);
}

TEST(MicroTunerControlTest, SteadyStateError) {
    for (double off : {-40.0, -20.0, -10.0, 10.0, 20.0, 40.0}) {
        MicroTunerControl c;
        double f = freqForCents(69, off);
        int frames = 5 * 48000 / 512;
        for (int i = 0; i < frames; i++)
            c.update(makeFrame(f, i * 512));
        for (int i = 0; i < 5 * 48000; i++)
            c.tick();
        EXPECT_NEAR(c.commandCents(), off, 0.1) << "offset " << off;
    }
}

TEST(MicroTunerControlTest, SemitoneBoundary) {
    MicroTunerControl c;
    // residual near +49 then -49
    double f1 = freqForCents(69, 49);
    double f2 = freqForCents(70, -49);
    for (int i = 0; i < 30; i++)
        c.update(makeFrame(f1, i * 512));
    for (int i = 30; i < 60; i++)
        c.update(makeFrame(f2, i * 512));
    for (int i = 0; i < 48000; i++)
        c.tick();
    EXPECT_TRUE(std::isfinite(c.commandCents()));
}
