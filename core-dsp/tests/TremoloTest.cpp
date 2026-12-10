#include "dsp/m5/Tremolo.h"
#include "support/BreathGlueReference.h"

#include <gtest/gtest.h>

#include <limits>

namespace {
using namespace dsp::m5;
namespace ref = breath_glue_ref;

TEST(Tremolo, RatePhaseAndDepthMeasuredFromPcm) {
    for (int fs : {44100, 48000}) {
        for (double f : {.5, 2., 4., 5., 7., 8.}) {
            for (double phase : {0., 90., 180.}) {
                Tremolo p;
                ASSERT_TRUE(p.prepare({.sampleRate = fs,
                                       .enabled = true,
                                       .depth = 1,
                                       .rateHz = f,
                                       .stereoPhaseDeg = phase}));
                std::vector<float> l((f == .5 ? 6 : 2) * fs, 1), r(l);
                ref::render(p, l, r);
                EXPECT_NEAR(ref::db(*std::min_element(l.begin(), l.end())), -1.5, .05);
                EXPECT_LE(*std::max_element(l.begin(), l.end()), 1);
                std::vector<double> crossings;
                const double zero = ref::linear(-.75);
                for (std::size_t i = 1; i < l.size(); ++i) {
                    if (l[i - 1] >= zero && l[i] < zero) {
                        crossings.push_back(i - 1 + (l[i - 1] - zero) / (l[i - 1] - l[i]));
                    }
                    l[i - 1] = static_cast<float>(ref::db(l[i - 1]));
                    r[i - 1] = static_cast<float>(ref::db(r[i - 1]));
                }
                l.back() = static_cast<float>(ref::db(l.back()));
                r.back() = static_cast<float>(ref::db(r.back()));
                ASSERT_GT(crossings.size(), 1u);
                EXPECT_NEAR(fs * (crossings.size() - 1) / (crossings.back() - crossings.front()), f,
                            f * .001);
                const auto left = ref::component(std::span<const float>(l), f / fs);
                const auto right = ref::component(std::span<const float>(r), f / fs);
                const double measured = std::arg(right / left) * 180 / std::numbers::pi;
                EXPECT_NEAR(std::remainder(measured - phase, 360), 0, .5);
            }
        }
    }
}

TEST(Tremolo, TempoClampVibratoFallbackAndExactNeutral) {
    Tremolo p;
    TremoloConfig c{.enabled = true, .division = 4, .vibratoFollow = true};
    ASSERT_TRUE(p.prepare(c));
    p.setRevision(7);
    auto frame = ref::frame();
    frame.bpm = 240;
    p.updateContext(frame);
    EXPECT_TRUE(p.rateClamped());
    EXPECT_EQ(p.effectiveRateHz(), 8);
    frame.bpm = 15;
    frame.validFlags |= frame.ValidVibrato;
    frame.vibratoRateHz = 5;
    p.updateContext(frame);
    EXPECT_FALSE(p.rateClamped());
    EXPECT_EQ(p.effectiveRateHz(), 5);
    frame.vibratoRateHz = std::numeric_limits<float>::infinity();
    p.updateContext(frame);
    EXPECT_EQ(p.effectiveRateHz(), 1);
    for (int n = 0; n < 4800; ++n) {
        ref::tick(p, 1);
    }
    EXPECT_EQ(p.currentRateHz(), 1);
    p.setRevision(8);
    p.updateContext(frame);
    EXPECT_EQ(p.effectiveRateHz(), 0);
    for (int n = 0; n < 960; ++n) {
        ref::tick(p, 1);
    }
    EXPECT_EQ(ref::tick(p, -1.4f), -1.4f);
    c.depth = 0;
    c.rateHz = 8;
    ASSERT_TRUE(p.setConfig(c));
    EXPECT_EQ(ref::tick(p, -.7f), -.7f);
    EXPECT_TRUE(std::signbit(ref::tick(p, -0.f)));
    EXPECT_EQ(p.latencySamples(), 0);
}

TEST(Tremolo, PhaseContinuityAndTransitionOracle) {
    Tremolo p;
    TremoloConfig c{.enabled = true, .depth = 1, .rateHz = 2};
    ASSERT_TRUE(p.prepare(c));
    p.anchorProjectPhase(6000);
    EXPECT_DOUBLE_EQ(p.phase(), .25);
    double phase = .25, residual = 0, resetMutant = 0;
    ref::Ramp rate{2, 2}, depth{1, 1}, stereo{.25, .25};
    for (int n = 0; n < 9000; ++n) {
        if (n == 795 || n == 832 || n == 4217) {
            c.rateHz = n == 795 ? 8 : n == 832 ? .5 : 7;
            c.depth = n == 832 ? 0 : 1;
            c.stereoPhaseDeg = n == 795 ? 180 : 0;
            ASSERT_TRUE(p.setConfig(c));
            rate.set(n, c.rateHz, 960);
            depth.set(n, c.depth, 960);
            stereo.set(n, c.stereoPhaseDeg / 360, 960);
        }
        float l = 1, r = 1;
        p.process(&l, &r, &l, &r, 1);
        const auto gain = [&](double cycles) {
            return ref::linear(-.75 * depth.at(n + 1) * (1 + ref::sine(cycles)));
        };
        residual = std::max(
            {residual, std::abs(l - gain(phase)), std::abs(r - gain(phase + stereo.at(n + 1)))});
        if (n == 795) {
            resetMutant = std::abs(l - gain(0));
        }
        phase += rate.at(n + 1) / 48000;
        phase -= std::floor(phase);
    }
    RecordProperty("peak_transition_residual", residual);
    EXPECT_LE(residual, .001);
    EXPECT_GT(resetMutant, .001);
}
} // namespace
