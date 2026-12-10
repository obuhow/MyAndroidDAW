#include "dsp/m5/BreathGroove.h"
#include "support/BreathGlueReference.h"

#include <gtest/gtest.h>

#include <limits>

namespace {
using namespace dsp::m5;
namespace ref = breath_glue_ref;

TEST(BreathGroove, EnvelopeT95AndNegativeControls) {
    for (int fs : {44100, 48000}) {
        for (double attack : {10., 13.716, 20.}) {
            for (double release : {120., 203.292, 250.}) {
                BreathGroove p;
                ASSERT_TRUE(p.prepare(
                    {.sampleRate = fs, .enabled = true, .attackMs = attack, .releaseMs = release}));
                p.setRevision(7);
                p.updateContext(ref::frame());
                for (int n = 1; n <= std::lround(fs * attack / 1000); ++n) {
                    ref::tick(p, 0);
                    EXPECT_NEAR(p.envelope(), 1 - std::pow(.05, n * 1000 / (fs * attack)), 3e-6);
                }
                const double peak = p.envelope();
                EXPECT_NEAR(peak, .95, .0002);
                EXPECT_GT(std::abs(peak - (1 - std::exp(-1.))), .3); // T63 mutant.
                p.updateContext(ModulationFrame::neutral());
                for (int n = 0; n < std::lround(fs * release / 1000); ++n) {
                    ref::tick(p, 0);
                }
                EXPECT_NEAR(p.envelope() / peak, .05, .0002);
                for (int n = 0; n < 2 * fs; ++n) {
                    ref::tick(p, 0);
                }
                EXPECT_EQ(p.envelope(), 0);
            }
        }
    }
}

TEST(BreathGroove, GainGridBellowsAndRevisionLoss) {
    for (bool bellows : {false, true}) {
        for (double duck : {0., 1.5, 2.5}) {
            for (float e : {0.f, .25f, .5f, .75f, 1.f}) {
                BreathGroove p;
                ASSERT_TRUE(p.prepare({.enabled = true,
                                       .maxDuckDb = duck,
                                       .filterDepth = 0,
                                       .bellowsPolarity = bellows}));
                p.setRevision(7);
                p.updateContext(ref::frame(e));
                float out = 0;
                for (int n = 0; n < 48000; ++n) {
                    out = ref::tick(p, 1);
                    ASSERT_LE(p.gainDb(), 0);
                }
                const double expected = -duck * (bellows ? (e > 0 ? 1 - e : 0) : e);
                EXPECT_NEAR(ref::db(out), expected, .00001);
                if (expected < -.2) {
                    EXPECT_GT(std::abs(ref::db(out) + expected), .25); // Gain-sign mutant.
                }
                p.setRevision(8);
                p.updateContext(ref::frame(1));
                for (int n = 0; n < 96000; ++n) {
                    out = ref::tick(p, 1);
                }
                EXPECT_EQ(out, 1);
                EXPECT_EQ(p.envelope(), 0);
            }
        }
    }
}

TEST(BreathGroove, FilterResponseStereoAndTimeVaryingBound) {
    for (int rate : {44100, 48000}) {
        for (double e : {.25, .5, 1.}) {
            BreathGroove p;
            ASSERT_TRUE(
                p.prepare({.sampleRate = rate, .enabled = true, .maxDuckDb = 0, .filterDepth = 1}));
            p.setRevision(7);
            p.updateContext(ref::frame(static_cast<float>(e)));
            const double fc = 12000 * (1 - e) + 800 * e;
            const double pole = std::exp(-ref::tau * fc / rate);
            for (double f : {100., 800., 2500., 8000., 18000.}) {
                std::vector<float> l(rate * 2), r(l.size());
                for (std::size_t n = 0; n < l.size(); ++n) {
                    l[n] = static_cast<float>(ref::sine(f * n / rate));
                }
                ref::render(p, l, r);
                const auto z = std::polar(1.0, -ref::tau * f / rate);
                const auto stage = (1 - pole) / (1.0 - pole * z);
                const auto expected = 1 - e + e * stage * stage;
                const auto measured =
                    ref::component(std::span<const float>(l).last(rate), f / rate);
                EXPECT_NEAR(ref::db(abs(measured)), ref::db(abs(expected)), .5);
                EXPECT_EQ(*std::max_element(r.begin(), r.end()), 0);
                EXPECT_LE(*std::max_element(l.begin(), l.end()), 1);
            }
        }
    }
}

TEST(BreathGroove, RuntimeConfigBypassAndNonfinite) {
    BreathGroove p;
    BreathGrooveConfig c{.enabled = true};
    ASSERT_TRUE(p.prepare(c));
    p.setRevision(7);
    p.updateContext(ref::frame());
    p.setEnabled(false);
    for (int i = 0; i < 960; ++i) {
        ref::tick(p, 1);
    }
    EXPECT_EQ(ref::tick(p, -1.2f), -1.2f);
    c.enabled = false;
    c.strength = 0;
    ASSERT_TRUE(p.setConfig(c));
    auto invalid = c;
    invalid.filterMinHz = std::numeric_limits<double>::quiet_NaN();
    EXPECT_FALSE(p.setConfig(invalid));
    p.setEnabled(true);
    for (int i = 0; i < 960; ++i) {
        ref::tick(p, 1);
    }
    EXPECT_EQ(ref::tick(p, 1), 1);
    EXPECT_EQ(ref::tick(p, std::numeric_limits<float>::infinity()), 0);
    EXPECT_EQ(std::signbit(ref::tick(p, -0.f)), true);
    EXPECT_EQ(p.latencySamples(), 0);
}

TEST(BreathGroove, SmoothReferenceAcrossActivityAndPolarityReversals) {
    constexpr int fs = 48000;
    BreathGrooveConfig c{.enabled = true, .attackMs = 10, .releaseMs = 250, .filterDepth = 1};
    BreathGroove p;
    ASSERT_TRUE(p.prepare(c));
    p.setRevision(7);
    ref::Ramp bellows, wet{1, 1}, gate;
    double target = 0, envelope = 0, first = 0, second = 0, worst = 0;
    for (int n = 0; n < 20000; ++n) {
        if (n == 0 || n == 155 || n == 1801 || n == 1817 || n == 4811 || n == 6741) {
            auto spoken = ref::frame(n % 2 ? .25f : 1.f);
            if (n == 4811) {
                spoken.vocalEnvelope = std::numeric_limits<float>::quiet_NaN();
            } else if (n == 1801) {
                spoken.revision = 9;
            } else if (n == 1817) {
                spoken.vocalEnvelope = 0;
            }
            p.updateContext(spoken);
            target = n == 1801 || n == 1817 || n == 4811 ? 0 : spoken.vocalEnvelope;
            gate.set(n, target > 0, 960);
            c.bellowsPolarity = n != 0 && n != 1817;
            c.enabled = n != 1801 && n != 4811;
            ASSERT_TRUE(p.setConfig(c));
            bellows.set(n, c.bellowsPolarity, 960);
            wet.set(n, c.enabled, 960);
        }
        const double time = target > envelope ? c.attackMs : c.releaseMs;
        const double a = std::pow(.05, 1000 / (fs * time));
        envelope = a * envelope + (1 - a) * target;
        const double polarity = bellows.at(n + 1);
        const double shape = envelope * (1 - polarity) + polarity * gate.at(n + 1) * (1 - envelope);
        const double pole = std::exp(-ref::tau * (12000 - 11200 * shape) / fs);
        const auto input = static_cast<float>(.8 * ref::sine(10073. * n / fs));
        first = (1 - pole) * input + pole * first;
        second = (1 - pole) * first + pole * second;
        const double blend = wet.at(n + 1) * shape;
        const double expected = ref::linear(-2.5 * blend) * (input * (1 - blend) + second * blend);
        worst = std::max(worst, std::abs(ref::tick(p, input) - expected));
    }
    RecordProperty("peak_transition_residual", worst);
    EXPECT_LE(worst, .001);
}
} // namespace
