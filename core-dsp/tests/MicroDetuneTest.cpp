#include "dsp/m5/MicroDetune.h"
#include "dsp/m5/DelayCompensation.h"
#include "support/BreathGlueReference.h"

#include <gtest/gtest.h>

#include <limits>

namespace {
using namespace dsp::m5;
namespace ref = breath_glue_ref;

double cents(double step) { return std::abs(1200 * std::log2(1 - step)); }

TEST(MicroDetune, StationaryGridRealDelayAndSinePhase) {
    const double bound = 1 - std::exp2(-4.0 / 1200);
    for (int fs : {44100, 48000}) {
        for (double rate : {.5, 2., 4., 5., 7., 8.}) {
            for (double ms : {0., .05, .10, .20}) {
                MicroDetune p;
                ASSERT_TRUE(p.prepare({fs, true, ms, rate, 0}));
                const double a = fs * std::min(ms / 1000, bound / (ref::tau * rate));
                auto prior = p.delays();
                double peak = 0, phaseError = 0;
                for (int n = 0; n < fs / rate + 32; ++n) {
                    constexpr double frequency = 1000;
                    const double time = frequency * n / fs;
                    float l = static_cast<float>(ref::sine(time));
                    float r = static_cast<float>(std::cos(ref::tau * time));
                    p.process(&l, &r, &l, &r, 1);
                    const auto d = p.delays();
                    peak = std::max(peak, cents(d[0] - prior[0]));
                    ASSERT_GE(d[0], p.minimumDelaySamples());
                    ASSERT_LE(d[0], p.maximumDelaySamples());
                    EXPECT_NEAR(d[0], p.latencySamples() + a * ref::sine(n * rate / fs), 5e-6);
                    EXPECT_EQ(d[0], d[1]);
                    if (n >= 32) {
                        const double expected = ref::tau * (n - d[0]) * frequency / fs;
                        phaseError = std::max(
                            phaseError,
                            std::abs(std::remainder(std::atan2(l, r) - expected, ref::tau)));
                    }
                    prior = d;
                }
                EXPECT_LE(peak, 4.000000001);
                EXPECT_LE(phaseError, 2e-6);
                EXPECT_GT(cents(.0002 * ref::tau * 8), 4); // No-bound mutant.
            }
        }
    }
}

TEST(MicroDetune, SlewDuringRateDepthPhaseAndBypassReversals) {
    MicroDetune p;
    MicroDetuneConfig config{.enabled = true, .amplitudeMs = .2, .stereoPhaseDeg = 180};
    ASSERT_TRUE(p.prepare(config));
    auto previous = p.delays();
    std::vector<float> l(50000), r(l.size());
    for (std::size_t n = 0; n < l.size(); ++n) {
        l[n] = static_cast<float>(ref::sine(n * .21));
        r[n] = static_cast<float>(ref::sine(n * .31));
    }
    const auto inputL = l;
    const auto inputR = r;
    const double bound = 1 - std::exp2(-4.0 / 1200);
    ref::Ramp amplitude{9.6, 9.6}, rate{.5, .5}, stereo{.5, .5};
    std::array<double, 2> referenceDelay{12, 12};
    double phase = 0, peakError = 0, peakCents = 0;
    bool bypass = false;
    for (std::size_t n = 0; n < l.size(); ++n) {
        if (n >= 10000 && n % 173 == 0 && n < 35000) {
            config.rateHz = n % 2 ? .5 : 8;
            config.amplitudeMs = n % 2 ? .2 : .05;
            config.stereoPhaseDeg = n % 2 ? 0 : 180;
            ASSERT_TRUE(p.setConfig(config));
            bypass = n % 3 == 0;
            p.setBypassed(bypass);
            amplitude.set(n, bypass ? 0 : config.amplitudeMs * 48, 960);
            rate.set(n, config.rateHz, 960);
            stereo.set(n, config.stereoPhaseDeg / 360, 960);
        }
        if (n == 35000) {
            p.setBypassed(true);
            amplitude.set(n, 0, 960);
        }
        p.process(&l[n], &r[n], &l[n], &r[n], 1);
        const auto d = p.delays();
        const double speed = rate.at(n + 1);
        const double a = std::min(amplitude.at(n + 1), 48000 * bound / (ref::tau * speed));
        for (int ch = 0; ch < 2; ++ch) {
            const double target = 12 + a * ref::sine(phase + ch * stereo.at(n + 1));
            referenceDelay[ch] += std::clamp(target - referenceDelay[ch], -bound, bound);
            peakCents = std::max(peakCents, cents(d[ch] - previous[ch]));
        }
        if (n >= 32) {
            for (int ch = 0; ch < 2; ++ch) {
                const auto &input = ch == 0 ? inputL : inputR;
                const double delay = referenceDelay[ch];
                const int lag = static_cast<int>(delay);
                double exact = 0;
                std::complex<double> response{};
                for (int k = -1; k <= 2; ++k) {
                    double weight = 1;
                    for (int j = -1; j <= 2; ++j) {
                        if (j != k) {
                            weight *= (delay - lag - j) / (k - j);
                        }
                    }
                    exact += weight * input[n - lag - k];
                    response += weight * std::polar(1.0, -ref::tau * (ch == 0 ? .21 : .31) * k);
                }
                const auto amplitudeSquared = std::norm(response);
                EXPECT_GT(amplitudeSquared, .54);
                EXPECT_LE(amplitudeSquared, 1.000001);
                peakError = std::max(peakError, std::abs((ch == 0 ? l[n] : r[n]) - exact));
            }
        }
        if (n >= 41000) {
            EXPECT_EQ(l[n], inputL[n - p.latencySamples()]);
            EXPECT_EQ(r[n], inputR[n - p.latencySamples()]);
        }
        previous = d;
        phase += speed / 48000;
    }
    RecordProperty("peak_transition_residual", peakError);
    RecordProperty("peak_time_map_cents", peakCents);
    EXPECT_LE(peakCents, 4);
    EXPECT_LE(peakError, .001);
    config.enabled = false;
    EXPECT_FALSE(p.setConfig(config));
    EXPECT_EQ(p.latencySamples(), 12);
}

TEST(MicroDetune, AlignedBypassAndAcceptedPdc) {
    for (int fs : {44100, 48000}) {
        MicroDetune p;
        ASSERT_TRUE(p.prepare({fs, false}));
        EXPECT_EQ(p.latencySamples(), 0);
        EXPECT_EQ(ref::tick(p, 1.02f), 1.02f);
        ASSERT_TRUE(p.prepare({fs, true, 0}));
        const auto plan = DelayCompensation::plan({{0, p.latencySamples(), 47}, {47}});
        ASSERT_TRUE(plan.ok);
        EXPECT_EQ(plan.maxLatency, p.latencySamples() + 47);
        DelayLine line;
        ASSERT_TRUE(line.prepare(plan.compensation[1]));
        std::array<float, 64> l{}, r{}, aligned{}, alignedR{};
        l[0] = -1.07f;
        r[2] = .25f;
        line.process(l.data(), r.data(), aligned.data(), alignedR.data(), l.size());
        p.process(l.data(), r.data(), l.data(), r.data(), l.size());
        EXPECT_EQ(l, aligned);
        EXPECT_EQ(r, alignedR);
        EXPECT_EQ(l[p.latencySamples()], -1.07f);
        EXPECT_EQ(l[0], 0);
        p.reset();
        EXPECT_EQ(ref::tick(p, std::numeric_limits<float>::quiet_NaN()), 0);
    }
}
} // namespace
