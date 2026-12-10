#include "dsp/m5/Glue.h"
#include "support/BreathGlueReference.h"

#include <gtest/gtest.h>

#include <limits>

namespace {
using namespace dsp::m5;
namespace ref = breath_glue_ref;

TEST(Glue, TransferAccuracyBoundsSymmetryAndSmallSignalGain) {
    Glue p;
    double worst = 0;
    for (int drive = 0; drive <= 48; ++drive) {
        for (int bias = 0; bias <= 30; ++bias) {
            const double d = drive * .25, b = bias / 100.;
            ASSERT_TRUE(p.prepare({.enabled = true, .driveDb = d, .bias = b}));
            EXPECT_EQ(p.transfer(0), 0);
            double prev = -1;
            for (int j = -1024; j <= 1024; ++j) {
                const float x = j / 256.f;
                const double actual = p.transfer(x);
                const double expected = ref::saturation(x, d, b);
                worst = std::max(worst, std::abs(actual - expected));
                ASSERT_GE(actual, prev);
                ASSERT_LE(std::abs(actual), 1);
                if (bias == 0) {
                    EXPECT_EQ(actual, -p.transfer(-x));
                }
                prev = actual;
            }
            constexpr float small = 1e-4f;
            const double measured = (p.transfer(small) - p.transfer(-small)) / (2 * small);
            EXPECT_NEAR(measured, ref::linear(d) * (1 - std::tanh(b)), .001);
            if (bias == 30) {
                EXPECT_GT(std::abs(p.transfer(1) + p.transfer(-1)), .1);
                const double wrong =
                    (std::tanh(-ref::linear(d) + b) - std::tanh(b)) / (1 - std::tanh(b));
                EXPECT_GT(std::abs(p.transfer(-1) - wrong), .1);
            }
        }
    }
    RecordProperty("peak_transfer_error", worst);
    EXPECT_LE(worst, 2e-6);
    EXPECT_EQ(p.transfer(-std::numeric_limits<float>::max()), -1);
    EXPECT_LE(std::abs(p.transfer(std::numeric_limits<float>::max())), 1);
    EXPECT_EQ(p.transfer(std::numeric_limits<float>::quiet_NaN()), 0);
}

TEST(Glue, DcBlockResponseResidualResetAndMissingBlockerControl) {
    for (int fs : {44100, 48000}) {
        GlueDcBlocker blocker;
        ASSERT_TRUE(blocker.prepare(fs));
        const double pole = std::exp(-ref::tau * 20 / fs);
        for (double f : {5., 20., 100., 1000.}) {
            std::vector<double> captured(fs);
            const auto z = std::polar(1.0, -ref::tau * f / fs);
            const auto transfer = (1 + pole) / 2 * (1.0 - z) / (1.0 - pole * z);
            for (int n = 0; n < 2 * fs; ++n) {
                const double y = blocker.tick(.25 + std::cos(ref::tau * f * n / fs) * .2);
                if (n >= fs) {
                    captured[n - fs] = y;
                }
            }
            const auto response = ref::component(std::span<const double>(captured), f / fs);
            EXPECT_NEAR(std::abs(response - .2 * transfer), 0, 2e-13);
            EXPECT_NEAR(std::accumulate(captured.begin(), captured.end(), 0.0) / fs, 0, 1e-12);
        }
        blocker.reset();
        EXPECT_NEAR(blocker.tick(1), (1 + pole) / 2, 1e-14);
        double settled = 0;
        for (int i = 0; i < fs / 10; ++i) {
            settled = blocker.tick(1);
        }
        EXPECT_LT(std::abs(settled), 1e-4);
        EXPECT_TRUE(std::isfinite(blocker.tick(std::numeric_limits<double>::infinity())));
        blocker.reset();
        EXPECT_EQ(blocker.tick(0), 0);

        Glue p;
        ASSERT_TRUE(p.prepare({.sampleRate = fs, .enabled = true, .driveDb = 12, .bias = .3}));
        std::vector<float> l(fs / 5), r(l.size());
        for (std::size_t n = 0; n < l.size(); ++n) {
            l[n] = static_cast<float>(.25 * ref::sine(1000. * n / fs));
        }
        constexpr ref::GlueControls controls[]{{.drive = 12, .bias = .3}};
        const auto mutant = ref::glue(l, fs, controls, false);
        ref::render(p, l, r);
        const auto dc = [fs](const auto &signal) {
            return std::accumulate(signal.begin() + fs / 10, signal.end(), 0.0) / (fs / 10);
        };
        EXPECT_LE(std::abs(dc(l)), .0001);
        EXPECT_GT(std::abs(dc(mutant)), .0001);
        EXPECT_EQ(*std::max_element(r.begin(), r.end()), 0);
    }
}

TEST(Glue, BareAndCompleteHarmonicsAndMandatoryFixture) {
    for (int fs : {44100, 48000}) {
        const int period = fs / std::gcd(fs, 1000);
        for (double drive : {6., 12.}) {
            for (double bias : {0., .08, .3}) {
                Glue p;
                ASSERT_TRUE(
                    p.prepare({.sampleRate = fs, .enabled = true, .driveDb = drive, .bias = bias}));
                std::vector<float> l(fs / 4 + period), r(l.size());
                std::vector<double> bare(period), bareRef(period);
                for (std::size_t n = 0; n < l.size(); ++n) {
                    l[n] = static_cast<float>(ref::linear(-12) * ref::sine(1000. * n / fs));
                    if (n < bare.size()) {
                        bare[n] = p.transfer(l[n]);
                        bareRef[n] = ref::saturation(l[n], drive, bias);
                    }
                }
                const ref::GlueControls c[]{{.drive = drive, .bias = bias}};
                const auto reference = ref::glue(l, fs, c);
                ref::render(p, l, r);
                const auto actual = std::span<const float>(l).last(period);
                const auto expected = std::span<const double>(reference).last(period);
                const auto compare = [fs](auto a, auto b) {
                    double actualPower = 0, expectedPower = 0;
                    const double actualFundamental = abs(ref::component(a, 1000. / fs));
                    const double expectedFundamental = abs(ref::component(b, 1000. / fs));
                    EXPECT_NEAR(actualFundamental, expectedFundamental, 2e-6);
                    for (int k = 2; k * 2000 < fs; ++k) {
                        const auto actualLine = ref::component(a, k * 1000. / fs);
                        const auto expectedLine = ref::component(b, k * 1000. / fs);
                        EXPECT_LE(abs(actualLine - expectedLine), 2e-6);
                        actualPower += norm(actualLine);
                        expectedPower += norm(expectedLine);
                    }
                    const double thd = std::sqrt(expectedPower) / expectedFundamental;
                    EXPECT_NEAR(std::sqrt(actualPower) / actualFundamental, thd,
                                std::max(1e-5, .1 * thd));
                };
                compare(std::span<const double>(bare), std::span<const double>(bareRef));
                compare(actual, expected);
                // Same-topology PCM numerical residual backs the separate
                // high-rate alias witness, including bins overlapping harmonics.
                std::vector<double> residual(period);
                for (int n = 0; n < period; ++n) {
                    residual[n] = actual[n] - expected[n];
                    EXPECT_LE(std::abs(residual[n]), 2e-6);
                }
                for (int k = 1; k < period / 2; ++k) {
                    EXPECT_LE(abs(ref::component(std::span<const double>(residual),
                                                 static_cast<double>(k) / period)),
                              4e-6);
                }
            }
        }
    }
}

TEST(Glue, ImpulseLatencyDryWetAndOutputCeiling) {
    for (int fs : {44100, 48000}) {
        for (double mix : {0., .25, .5, .75, 1.}) {
            Glue p;
            ASSERT_TRUE(p.prepare({.sampleRate = fs, .enabled = true, .mix = mix}));
            std::vector<float> l(4096), r(l.size());
            l[0] = .001f;
            l[256] = 1.7f;
            r[67] = -1.9f;
            l[1024] = -std::numeric_limits<float>::max();
            r[1024] = std::numeric_limits<float>::max();
            const auto dry = l;
            const ref::GlueControls c[]{{.mix = mix}};
            const auto expected = ref::glue(l, fs, c);
            ref::render(p, l, r);
            EXPECT_EQ(p.latencySamples(), 47);
            EXPECT_EQ(std::max_element(l.begin(), l.begin() + 128) - l.begin(), p.latencySamples());
            EXPECT_NEAR(l[47], expected[47], 2e-6);
            for (std::size_t n = 0; n < l.size(); ++n) {
                EXPECT_TRUE(std::isfinite(l[n]));
                EXPECT_TRUE(std::isfinite(r[n]));
                if (mix == 0) {
                    EXPECT_EQ(l[n], n < 47 ? 0 : dry[n - 47]);
                } else if (mix == 1) {
                    EXPECT_LE(std::abs(l[n]), .99f);
                    EXPECT_LE(std::abs(r[n]), .99f);
                }
                if (n < 1024) {
                    EXPECT_NEAR(l[n], expected[n], 2e-6);
                }
            }
            if (mix == 0) {
                EXPECT_EQ(l[303], 1.7f);
                EXPECT_NE(l[256], 1.7f); // Broken aligned bypass.
            }
        }
    }
    EXPECT_EQ(Glue::protect(.9), .9);
    EXPECT_NEAR((Glue::protect(.90000001) - .9) / 1e-8, 1, 1e-6);
    EXPECT_NEAR(Glue::protect(1), ref::protection(1), 1e-15);
    EXPECT_LE(Glue::protect(std::numeric_limits<double>::max()), .99);
}

TEST(Glue, RuntimeMixDriveBiasAndBypassAgainstSmoothReference) {
    Glue p;
    GlueConfig c{.enabled = true};
    ASSERT_TRUE(p.prepare(c));
    std::vector<float> l(8192), r(l.size());
    std::vector<ref::GlueControls> controls(l.size());
    ref::Ramp drive{ref::linear(6), ref::linear(6)}, bias{.08, .08}, mix{1, 1};
    const int changes[]{901, 911, 936, 2791, 4000, 6001};
    for (std::size_t n = 0; n < l.size(); ++n) {
        l[n] = n % 113 == 0 ? -.99f : static_cast<float>(.8 * ref::sine(1879. * n / 48000));
    }
    const auto input = l;
    double peak = 0;
    for (int n = 0; n < static_cast<int>(l.size()); ++n) {
        if (std::find(std::begin(changes), std::end(changes), n) != std::end(changes)) {
            const bool bypass = n == 901 || n == 936 || n == 6001;
            c.driveDb = n % 2 ? 12 : 0;
            c.bias = n % 2 ? .3 : 0;
            c.mix = n % 2 ? 1 : .25;
            ASSERT_TRUE(p.setConfig(c));
            p.setBypassed(bypass);
            drive.set(n, ref::linear(c.driveDb), 960);
            bias.set(n, c.bias, 960);
            mix.set(n, bypass ? 0 : c.mix, 960);
        }
        controls[n] = {
            .bias = bias.at(n + 1), .mix = mix.at(n + 1), .driveLinear = drive.at(n + 1)};
        p.process(&l[n], &r[n], &l[n], &r[n], 1);
    }
    const auto expected = ref::glue(input, 48000, controls);
    for (std::size_t n = 0; n < l.size(); ++n) {
        peak = std::max(peak, std::abs(l[n] - expected[n]));
    }
    RecordProperty("peak_transition_residual", peak);
    EXPECT_LE(peak, .001);
    EXPECT_EQ(p.mix(), 0);
    EXPECT_EQ(l.back(), input[l.size() - 1 - p.latencySamples()]);
    EXPECT_EQ(p.latencySamples(), 47);
    p.reset();
    EXPECT_EQ(ref::tick(p, std::numeric_limits<float>::infinity()), 0);
    Glue disabled;
    ASSERT_TRUE(disabled.prepare());
    EXPECT_EQ(disabled.latencySamples(), 0);
    EXPECT_EQ(ref::tick(disabled, -1.5f), -1.5f);
}
} // namespace
