#include "dsp/m5/GhostHarmony.h"

#include "support/HarmonicReturnsReference.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <limits>
#include <vector>

namespace dsp::m5 {
namespace {

namespace ref = harmonic_reference;

GhostCommand command(int midi, double cents = 0, float amplitude = 1) {
    return {{midi, 3, 32}, 7, cents, amplitude};
}

double peakFrequency(const std::vector<double> &pcm, double expected, int fs) {
    double low = expected * .995;
    double high = expected * 1.005;
    for (int i = 0; i < 34; ++i) {
        const double a = (2 * low + high) / 3;
        const double b = (low + 2 * high) / 3;
        if (std::norm(ref::project(pcm, a, fs)) < std::norm(ref::project(pcm, b, fs))) {
            low = a;
        } else {
            high = b;
        }
    }
    return (low + high) / 2;
}

std::vector<double> spectralFixture(int fs, int midi, double cents, int seconds = 2,
                                    double lpfHz = 3000) {
    GhostHarmony synth;
    EXPECT_TRUE(synth.prepare({.sampleRate = fs, .levelDb = -24, .enabled = true, .lpfHz = lpfHz}));
    synth.setRevision(7);
    const auto note = command(midi, cents);
    std::vector<double> pcm(fs);
    for (int i = 0; i < fs * seconds; ++i) {
        const float y = synth.tick(note);
        EXPECT_TRUE(std::isfinite(y));
        EXPECT_LE(std::abs(y), 0.0630957344);
        if (i >= fs * (seconds - 1)) {
            const double n = i - fs * (seconds - 1);
            pcm[static_cast<std::size_t>(n)] = y * (.5 - .5 * std::cos(2 * ref::pi * n / (fs - 1)));
        }
    }
    return pcm;
}

TEST(GhostHarmony, AuthoredLpfAttenuatesUpperHarmonicAtMatchedLevel) {
    GhostHarmony synth;
    EXPECT_FALSE(synth.prepare({.lpfHz = 2499}));
    EXPECT_FALSE(synth.prepare({.lpfHz = 4001}));
    EXPECT_FALSE(synth.prepare({.lpfHz = std::numeric_limits<double>::quiet_NaN()}));
    for (const int rate : {44100, 48000}) {
        const auto closed = spectralFixture(rate, 84, 0, 2, 2500);
        const auto open = spectralFixture(rate, 84, 0, 2, 4000);
        const auto fundamental = ref::midi(84);
        const auto relativeThird = [&](const auto &pcm) {
            return std::abs(ref::project(pcm, 3 * fundamental, rate)) /
                   std::abs(ref::project(pcm, fundamental, rate));
        };
        EXPECT_LT(relativeThird(closed), 0.8 * relativeThird(open));
    }
}

TEST(GhostHarmony, MeasuredEtJiAndFoldedPitchMatchIndependentRatios) {
    constexpr std::array<int, 4> intervals{3, 4, 8, 9};
    constexpr std::array<double, 4> ratios{6.0 / 5, 5.0 / 4, 8.0 / 5, 5.0 / 3};
    double worstError = 0;
    for (int fs : {44100, 48000}) {
        for (std::size_t i = 0; i < intervals.size(); ++i) {
            for (bool fold : {false, true}) {
                const int vocal = fold ? 84 : 60;
                const int ghost = vocal + intervals[i] - (fold ? 12 : 0);
                for (bool ji : {false, true}) {
                    for (double center : {0.0, 17.0}) {
                        const double ratio = ji ? ratios[i] : std::pow(2.0, intervals[i] / 12.0);
                        const double f = ref::midi(vocal) * ratio * (fold ? .5 : 1) *
                                         std::pow(2.0, center / 1200.0);
                        const double correction = 1200 * std::log2(f / ref::midi(ghost));
                        const auto pcm = spectralFixture(fs, ghost, correction);
                        const double observed = peakFrequency(pcm, f, fs);
                        const double error = std::abs(1200 * std::log2(observed / f));
                        EXPECT_LE(error, .5);
                        worstError = std::max(worstError, error);
                    }
                }
            }
        }
    }
    const auto wrongJi = spectralFixture(48000, 64, 0);
    const double expectedJi = ref::midi(60) * 1.25;
    EXPECT_GT(std::abs(1200 * std::log2(peakFrequency(wrongJi, expectedJi, 48000) / expectedJi)),
              .5);
    RecordProperty("max_pitch_error_cents", ref::metric(worstError));
}

TEST(GhostHarmony, AttackAndReleaseUseDocumentedEnvelopeTimesAndReachExactSilence) {
    for (int rate : {44100, 48000}) {
        for (double release : {400.0, 600.0, 800.0}) {
            GhostHarmony synth;
            ASSERT_TRUE(synth.prepare({.sampleRate = rate, .releaseMs = release, .enabled = true}));
            synth.setRevision(7);
            const auto note = command(69);
            EXPECT_EQ(synth.tick({}), 0.0f);
            std::size_t attackSample = 0;
            while (attackSample < static_cast<std::size_t>(rate) &&
                   synth.diagnostics()[0].amplitude < .95) {
                synth.tick(note);
                ++attackSample;
            }
            EXPECT_NEAR(attackSample, rate * .150, rate * .030);
            const auto initial = synth.diagnostics()[0].amplitude;
            std::size_t releaseSample = 0;
            while (releaseSample < static_cast<std::size_t>(rate) &&
                   synth.diagnostics()[0].amplitude > .001 * initial) {
                synth.tick({});
                ++releaseSample;
            }
            EXPECT_NEAR(releaseSample, rate * release / 1000, rate * release / 5000);
            const auto suffix =
                std::to_string(rate) + "_" + std::to_string(static_cast<int>(release));
            RecordProperty("attack_samples_" + suffix, std::to_string(attackSample));
            RecordProperty("release_samples_" + suffix, std::to_string(releaseSample));
            for (int i = 0; i < rate * 2; ++i) {
                synth.tick({});
            }
            EXPECT_EQ(synth.tick({}), 0.0f);
            EXPECT_EQ(synth.diagnostics()[0].midi, -1);
        }
    }
}

TEST(GhostHarmony, PhaseContinuityAndRetiringSlotArePreservedDuringRapidTransitions) {
    GhostHarmony synth;
    ASSERT_TRUE(synth.prepare({.enabled = true}));
    synth.setRevision(7);
    for (int i = 0; i < 17000; ++i) {
        synth.tick(command(60));
    }
    const auto before = synth.diagnostics();
    synth.tick(command(60, 0, .7f));
    const auto consecutive = synth.diagnostics();
    const double expected = before[0].phase + ref::midi(60) / 48000;
    EXPECT_NEAR(consecutive[0].phase, expected - std::floor(expected), 1e-14);
    synth.tick(command(72));
    const auto two = synth.diagnostics();
    EXPECT_EQ(two[0].midi, 60);
    EXPECT_EQ(two[1].midi, 72);
    for (int i = 0; i < 30000; ++i) {
        EXPECT_LE(std::abs(synth.tick(command(84))), .0630957344);
    }
    EXPECT_EQ(synth.diagnostics()[0].midi, 60);
    EXPECT_EQ(synth.diagnostics()[1].midi, 72);
}

TEST(GhostHarmony, StereoBypassResetAndStaleOrNonfiniteControls) {
    GhostHarmony synth;
    ASSERT_TRUE(synth.prepare({}));
    synth.setRevision(7);
    std::vector<GhostCommand> input(24000, command(69));
    std::vector<float> left(input.size()), right(input.size());
    synth.process(input.data(), left.data(), right.data(), input.size());
    EXPECT_TRUE(std::all_of(left.begin(), left.end(), [](float x) { return x == 0; }));
    synth.setEnabled(true);
    synth.process(input.data(), left.data(), right.data(), input.size());
    EXPECT_EQ(left, right);
    EXPECT_GT(*std::max_element(left.begin(), left.end()), .005f);
    synth.setEnabled(false);
    synth.process(input.data(), left.data(), right.data(), 960);
    EXPECT_EQ(left[959], 0);
    synth.setRevision(8);
    synth.reset();
    synth.setEnabled(true);
    EXPECT_EQ(synth.tick(input[0]), 0);
    input[0].revision = 8;
    input[0].correctionCents = std::numeric_limits<double>::quiet_NaN();
    EXPECT_EQ(synth.tick(input[0]), 0);
    EXPECT_EQ(synth.latencySamples(), 0);
}

TEST(GhostHarmony, OscillatorUnintendedSpectralResidualBelowFloorAtRangeEdges) {
    for (int fs : {44100, 48000}) {
        for (int midi : {48, 84}) {
            for (double cents : {-50.0, 50.0}) {
                const auto pcm = spectralFixture(fs, midi, cents);
                const double f = ref::midi(midi + cents / 100);
                const ref::Butterworth high(200, fs, true);
                const ref::Butterworth low(3000, fs, false);
                std::array<std::complex<double>, 3> phasors{};
                for (int h = 1; h <= 3; ++h) {
                    phasors[h - 1] = high.response(h * f, fs) * low.response(h * f, fs) *
                                     std::polar(1.0, 2 * ref::pi * h * f);
                }
                // Reference: a dense cycle of the continuous protected waveform.
                // In-band distortion harmonics are not folded alias components.
                constexpr int phases = 4096;
                std::array<double, phases> cycle{};
                std::vector<std::complex<double>> inBand;
                for (int n = 0; n < phases; ++n) {
                    const double phase = 2 * ref::pi * n / phases;
                    const double x = ((phasors[0] * std::polar(1.0, phase)).imag() +
                                      .35 * (phasors[1] * std::polar(1.0, 2 * phase)).imag() +
                                      .15 * (phasors[2] * std::polar(1.0, 3 * phase)).imag()) /
                                     1.5;
                    cycle[n] = std::pow(10.0, -1.2) * x / std::pow(1.0 + std::pow(x, 8), .125);
                }
                for (int h = 0; h * f < fs / 2.0; ++h) {
                    inBand.push_back(ref::project(cycle, h, phases) *
                                     ((h == 0 ? 1.0 : 2.0) / phases));
                }
                double power = 0;
                for (std::size_t n = 0; n < pcm.size(); ++n) {
                    double reconstructed = 0;
                    const auto phase = std::polar(1.0, 2 * ref::pi * f * n / fs);
                    std::complex<double> harmonic{1, 0};
                    for (auto coefficient : inBand) {
                        reconstructed += (coefficient * harmonic).real();
                        harmonic *= phase;
                    }
                    const double window = .5 - .5 * std::cos(2 * ref::pi * n / (fs - 1));
                    power += std::pow(pcm[n] - reconstructed * window, 2);
                }
                // Cauchy-Schwarz bounds a Hann-normalized amplitude by 4*RMS.
                const double bound = 4 * std::sqrt(power / pcm.size());
                EXPECT_LE(bound, 1e-4);
                RecordProperty("alias_bound_" + std::to_string(fs) + "_" + std::to_string(midi) +
                                   "_" + std::to_string(static_cast<int>(cents)),
                               ref::metric(bound));
            }
        }
    }
}

TEST(GhostHarmony, TransitionResidualExcludesLegitimateWaveformAndEnvelopes) {
    constexpr int fs = 48000;
    constexpr double level = .6f;
    const auto attack = [](int elapsed) {
        return level * (1 - std::pow(.05, elapsed / (.150 * fs)));
    };
    const auto release = [](double initial, int elapsed) {
        const double amplitude = initial * std::pow(.001, elapsed / (.600 * fs));
        return amplitude < 1e-7 ? 0.0 : amplitude;
    };
    const auto carrier = [](int midi, int elapsed) {
        const double p = 2 * ref::pi * elapsed * ref::midi(midi) / fs;
        return (std::sin(p) + .35 * std::sin(2 * p) + .15 * std::sin(3 * p)) / 1.5;
    };
    const double gain = std::pow(10.0, -27.0 / 20);
    for (bool toggle : {false, true}) {
        GhostHarmony synth;
        ASSERT_TRUE(synth.prepare({.enabled = true}));
        synth.setRevision(7);
        ref::Butterworth high(200, fs, true);
        ref::Butterworth low(3000, fs, false);
        int bypass = 960;
        double residual = 0;
        double brokenBypass = 0;
        const auto beforeResume = release(attack(64), 48000 - 24064);
        const double beforeInvalid =
            level + (beforeResume - level) * std::pow(.05, 48000 / (.150 * fs));
        for (int t = 0; t < 175000; ++t) {
            const int selected = t < 7200    ? -1
                                 : t < 24000 ? 60
                                 : t < 24064 ? 72
                                 : t < 24128 ? 84
                                 : t < 48000 ? 60
                                 : t < 96000 ? 72
                                             : -1;
            const bool enabled = !toggle || (t / 4800) % 2 == 0;
            synth.setEnabled(enabled);
            bypass = std::clamp(bypass + (enabled ? 1 : -1), 0, 960);
            const double p = bypass / 960.0;
            const double w60 = t < 7200    ? 0
                               : t < 24000 ? attack(t - 7200)
                                           : release(attack(24000 - 7200), t - 24000);
            const double w72 = t < 24000   ? 0
                               : t < 24064 ? attack(t - 24000)
                               : t < 48000 ? release(attack(64), t - 24064)
                               : t < 96000 ? level + (beforeResume - level) *
                                                         std::pow(.05, (t - 48000) / (.150 * fs))
                                           : release(beforeInvalid, t - 96000);
            const double wet =
                low.tick(high.tick((w60 * carrier(60, t - 7200) + w72 * carrier(72, t - 24000)) /
                                   std::max(1.0, w60 + w72)));
            const double protectedWet = gain * wet / std::pow(1 + std::pow(wet, 8), .125);
            const double expected = p * p * (3 - 2 * p) * protectedWet;
            const float actual = synth.tick(command(selected, 0, level));
            residual = std::max(residual, std::abs(actual - expected));
            brokenBypass = std::max(brokenBypass, std::abs(protectedWet - expected));
        }
        EXPECT_LE(residual, .001);
        if (toggle) {
            EXPECT_GT(brokenBypass, .001);
        }
        RecordProperty(toggle ? "bypass_transition_residual" : "transition_residual",
                       ref::metric(residual));
    }
}

} // namespace
} // namespace dsp::m5
