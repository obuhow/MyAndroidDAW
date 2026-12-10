#include "dsp/m5/SympatheticResonator.h"

#include "support/HarmonicReturnsReference.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <limits>
#include <vector>

namespace dsp::m5 {
namespace {

namespace ref = harmonic_reference;

std::vector<double> impulse(double hz, double q, int fs) {
    const ref::Mode reference{hz, q, static_cast<double>(fs)};
    SympatheticResonator::ModalCoefficients coefficients{};
    EXPECT_TRUE(SympatheticResonator::ModalCoefficients::design(hz, q, fs, coefficients));
    EXPECT_GT(coefficients.a2, 0);
    EXPECT_LT(coefficients.a2, 1);
    EXPECT_LT(coefficients.a1 * coefficients.a1 - 4 * coefficients.a2, 0);
    const auto length = static_cast<std::size_t>(std::ceil(26.0 / -std::log(reference.radius())));
    std::vector<double> pcm(length);
    SympatheticResonator::ModalState mode;
    for (std::size_t i = 0; i < pcm.size(); ++i) {
        pcm[i] = mode.tick(i == 0 ? 1.0 : 0.0, coefficients);
    }
    EXPECT_TRUE(std::all_of(pcm.begin(), pcm.end(), [](double x) { return std::isfinite(x); }));
    return pcm;
}

struct Response {
    double peak;
    double q;
    double targetDb;
    double lowerRejection;
    double upperRejection;
    double pointError;
};

Response measure(const std::vector<double> &pcm, double hz, double q, int fs) {
    const ref::Mode mode{hz, q, static_cast<double>(fs)};
    const auto gain = [&](double f) { return std::abs(ref::project(pcm, f, fs)); };
    const auto db = [&](double f) { return ref::db(gain(f)); };
    const double expectedPeak = mode.peak();
    const double step = hz / (256 * q);
    const double left = db(expectedPeak - step);
    const double center = db(expectedPeak);
    const double right = db(expectedPeak + step);
    const double peak = expectedPeak + step * (left - right) / (2 * (left + right - 2 * center));
    const double lower = ref::halfPower(gain, peak, hz * (1 - 1 / q));
    const double upper = ref::halfPower(gain, peak, hz * (1 + 1 / q));
    const double semitone = std::pow(2.0, 1.0 / 12);
    const double adjacentLow = hz / semitone;
    const double adjacentHigh = hz * semitone;
    const auto analytical = [&](double f) { return mode.amplitude(f); };
    const double expectedLower = ref::halfPower(analytical, expectedPeak, hz * (1 - 1 / q));
    const double expectedUpper = ref::halfPower(analytical, expectedPeak, hz * (1 + 1 / q));
    double pointError = 0;
    for (double f : {expectedLower, expectedUpper, expectedPeak, hz, adjacentLow, adjacentHigh}) {
        pointError = std::max(pointError, std::abs(db(f) - ref::db(mode.amplitude(f))));
    }
    return {peak,
            peak / (upper - lower),
            db(hz),
            db(peak) - db(adjacentLow),
            db(peak) - db(adjacentHigh),
            pointError};
}

TEST(SympatheticResonator, ModalPcmMatchesIndependentFrequencyResponseAndQBoundary) {
    double worstPointError = 0;
    for (int fs : {44100, 48000}) {
        for (double q : {80.0, 87.0, std::nextafter(88.0, 80.0), 88.0, 160.0, 300.0}) {
            for (double hz :
                 {ref::midi(32.5), 55.0, 110.0, 220.0, 440.0, 880.0, 1760.0, ref::midi(115.5)}) {
                SCOPED_TRACE(::testing::Message() << fs << ' ' << hz << ' ' << q);
                const auto response = measure(impulse(hz, q, fs), hz, q, fs);
                EXPECT_NEAR(response.peak, hz, hz * .01);
                EXPECT_NEAR(response.q, q, q * .1);
                EXPECT_NEAR(response.targetDb, 0.0, .5);
                EXPECT_GE(response.lowerRejection, q < 88 ? 19.3 : 20.0);
                EXPECT_GE(response.upperRejection, q < 88 ? 19.3 : 20.0);
                EXPECT_LE(response.pointError, .05);
                worstPointError = std::max(worstPointError, response.pointError);
            }
        }
    }
    RecordProperty("maximum_pcm_point_error_db", ref::metric(worstPointError));
}

TEST(SympatheticResonator, LongNaturalDecayFollowsPoleTimeConstant) {
    constexpr int fs = 48000;
    constexpr double hz = 55;
    constexpr double q = 300;
    const auto pcm = impulse(hz, q, fs);
    const auto period = static_cast<std::size_t>(std::lround(fs / hz));
    const auto peak = [&](std::size_t start) {
        double value = 0;
        for (std::size_t i = start; i < start + period; ++i) {
            value = std::max(value, std::abs(pcm[i]));
        }
        return value;
    };
    const double tau = q / (ref::pi * hz);
    const auto separation = static_cast<std::size_t>(std::lround(4 * tau * fs));
    const double measured =
        -static_cast<double>(separation) / fs / std::log(peak(period + separation) / peak(period));
    EXPECT_NEAR(measured, tau, tau * .01);
    EXPECT_LT(peak(pcm.size() - period), 1e-10 * peak(period));
    RecordProperty("measured_tau_seconds", ref::metric(measured));
    RecordProperty("analytical_tau_seconds", ref::metric(tau));
}

TEST(SympatheticResonator, IndependentResponseDetectsWrongFrequencyQAndGain) {
    const auto wrongFrequency = measure(impulse(449, 160, 48000), 440, 160, 48000);
    EXPECT_GT(wrongFrequency.pointError, .05);
    const auto wrongQ = measure(impulse(440, 128, 48000), 440, 160, 48000);
    EXPECT_LT(wrongQ.q, 144);
    auto excessGain = impulse(440, 160, 48000);
    for (auto &sample : excessGain) {
        sample *= 2;
    }
    EXPECT_GT(measure(excessGain, 440, 160, 48000).targetDb, .5);
}

HarmonicContextFrame chord(int first, std::int64_t sample, std::uint64_t revision = 23) {
    HarmonicContextFrame frame{};
    frame.revision = revision;
    frame.frameIndex = sample;
    frame.validFlags = HarmonicContextFrame::ValidActiveNotes;
    frame.activeNoteCount = 8;
    for (std::size_t i = 0; i < frame.activeNoteCount; ++i) {
        frame.activeNotes[i] = {first + static_cast<int>(i), 1.0f, sample, sample + 48000};
    }
    return frame;
}

TEST(SympatheticResonator, PreservesVoicesAndBoundsOverlappingRetirement) {
    SympatheticResonator effect;
    ASSERT_TRUE(effect.prepare({.enabled = true}));
    effect.setRevision(23);
    effect.updateContext(chord(45, 0), 0);
    const auto selected = effect.diagnostics();
    for (std::size_t i = 0; i < selected.active.size(); ++i) {
        EXPECT_EQ(selected.active[i].midi, 45 + static_cast<int>(i));
        EXPECT_DOUBLE_EQ(selected.active[i].target, .125);
    }
    std::vector<float> left(24000, .2f), right(24000), wetLeft(24000), wetRight(24000);
    effect.process(left.data(), right.data(), wetLeft.data(), wetRight.data(), left.size());
    const auto previous = effect.diagnostics();
    effect.updateContext(chord(45, 23999), 23999);
    EXPECT_DOUBLE_EQ(effect.diagnostics().active[0].weight, previous.active[0].weight);
    effect.updateContext(chord(57, 24000), 24000);
    effect.process(left.data(), right.data(), wetLeft.data(), wetRight.data(), 64);
    effect.updateContext(chord(69, 24064), 24064);
    const auto crowded = effect.diagnostics();
    for (std::size_t i = 0; i < crowded.active.size(); ++i) {
        EXPECT_EQ(crowded.retiring[i].midi, 45 + static_cast<int>(i));
        EXPECT_EQ(crowded.active[i].midi, 57 + static_cast<int>(i));
        EXPECT_FALSE(crowded.active[i].feeding);
    }
    effect.process(left.data(), right.data(), wetLeft.data(), wetRight.data(), 19136);
    EXPECT_NEAR(effect.diagnostics().retiring[0].weight, previous.active[0].weight * .001, 1e-7);
    EXPECT_TRUE(std::all_of(wetRight.begin(), wetRight.end(), [](float y) { return y == 0; }));
}

TEST(SympatheticResonator, FundamentalPriorityAndStrongestContributionWinDuplicates) {
    SympatheticResonator effect;
    ASSERT_TRUE(effect.prepare({.maxVoices = 4, .enabled = true}));
    effect.setRevision(23);
    auto context = chord(69, 0);
    context.activeNotes[1] = {76, .4f, 0, 48000};
    context.activeNotes[2] = {81, .8f, 0, 48000};
    context.activeNoteCount = 3;
    effect.updateContext(context, 0);
    const auto selected = effect.diagnostics().active;
    constexpr std::array<int, 4> modes{69, 81, 76, 88};
    constexpr std::array<double, 4> raw{1, .8, .6, .48};
    for (std::size_t i = 0; i < modes.size(); ++i) {
        EXPECT_EQ(selected[i].midi, modes[i]);
        EXPECT_NEAR(selected[i].target, raw[i] / 2.88, 1e-8);
    }
    EXPECT_EQ(selected[4].midi, -1);
    EXPECT_FALSE(effect.prepare({.q = std::numeric_limits<double>::infinity()}));
    EXPECT_FALSE(effect.prepare({.modeCents = 50.01}));
    EXPECT_EQ(effect.diagnostics().active[0].midi, 69);
}

TEST(SympatheticResonator, DisabledBypassRevisionResetAndStereo) {
    SympatheticResonator effect;
    ASSERT_TRUE(effect.prepare({}));
    std::vector<float> left(24000), right(24000), wetLeft(24000), wetRight(24000);
    for (std::size_t i = 0; i < left.size(); ++i) {
        left[i] = static_cast<float>(std::sin(2 * ref::pi * 440 * i / 48000));
        right[i] = -left[i];
    }
    left[43] = std::numeric_limits<float>::infinity();
    right[43] = -left[43];
    effect.setRevision(23);
    effect.updateContext(chord(65, 0), 0);
    effect.process(left.data(), right.data(), wetLeft.data(), wetRight.data(), left.size());
    EXPECT_TRUE(std::all_of(wetLeft.begin(), wetLeft.end(), [](float y) { return y == 0; }));
    effect.setEnabled(true);
    effect.process(left.data(), right.data(), wetLeft.data(), wetRight.data(), left.size());
    EXPECT_GT(std::abs(*std::min_element(wetLeft.begin(), wetLeft.end())), .001f);
    for (std::size_t i = 0; i < left.size(); ++i) {
        EXPECT_EQ(wetLeft[i], -wetRight[i]);
        EXPECT_LE(std::abs(wetLeft[i]), std::pow(10.0, -.9));
    }
    effect.setEnabled(false);
    effect.process(left.data(), right.data(), wetLeft.data(), wetRight.data(), 960);
    EXPECT_EQ(wetLeft[959], 0);
    effect.setRevision(24);
    effect.reset();
    effect.setEnabled(true);
    effect.updateContext(chord(65, 0), 0);
    effect.process(left.data(), right.data(), wetLeft.data(), wetRight.data(), left.size());
    EXPECT_TRUE(std::all_of(wetLeft.begin(), wetLeft.end(), [](float y) { return y == 0; }));
    EXPECT_EQ(effect.latencySamples(), 0);
}

class ReferenceBank {
  public:
    void request(int first) {
        first_ = first;
        reconcile();
    }

    double render(double excitation) {
        const double vocal = high_.tick(excitation);
        double numerator = 0;
        double denominator = 0;
        bool freed = false;
        const auto sum = [&](std::vector<Trace> &voices, bool retiring) {
            for (auto &voice : voices) {
                const bool stillWanted = !retiring && wants(voice.midi);
                const double x = stillWanted ? vocal : 0.0;
                voice.positivePoleHistory = x - voice.x2 + voice.pole * voice.positivePoleHistory;
                voice.x2 = voice.x1;
                voice.x1 = x;
                const double out = std::imag(voice.pole * voice.positivePoleHistory) *
                                   voice.normalization / voice.pole.imag();
                numerator += voice.weight * out;
                denominator += voice.weight;
                const double target = stillWanted ? .125 : 0.0;
                voice.weight = target + (voice.weight - target) * (retiring ? release_ : attack_);
            }
            const auto removed = std::erase_if(voices, [&](const Trace &voice) {
                return (retiring || !wants(voice.midi)) && voice.weight < 1e-7 &&
                       std::abs(voice.positivePoleHistory) * voice.weight * voice.normalization <
                           1e-7;
            });
            freed = freed || removed != 0;
        };
        sum(active_, false);
        sum(retiring_, true);
        if (freed) {
            reconcile();
        }
        const double x = numerator / std::max(1.0, denominator);
        return x / (1.0 + std::abs(x));
    }

  private:
    struct Trace {
        explicit Trace(int note) : midi(note) {
            const ref::Mode mode{ref::midi(note), 160, 48000};
            pole = std::polar(mode.radius(), mode.theta());
            normalization = 1 / mode.unscaled(mode.frequency);
        }
        int midi;
        std::complex<double> pole;
        double normalization = 0;
        std::complex<double> positivePoleHistory{};
        double x1 = 0;
        double x2 = 0;
        double weight = 0;
    };

    bool wants(int midi) const { return first_ >= 0 && midi >= first_ && midi < first_ + 8; }

    void reconcile() {
        std::erase_if(active_, [&](const Trace &voice) {
            if (wants(voice.midi)) {
                return false;
            }
            if (voice.weight == 0) {
                return true;
            }
            if (retiring_.size() == 8) {
                return false;
            }
            retiring_.push_back(voice);
            return true;
        });
        for (int candidate = first_; first_ >= 0 && candidate < first_ + 8 && active_.size() < 8;
             ++candidate) {
            if (std::none_of(active_.begin(), active_.end(),
                             [&](const Trace &voice) { return voice.midi == candidate; })) {
                active_.emplace_back(candidate);
            }
        }
    }

    ref::Butterworth high_{120, 48000, true};
    std::vector<Trace> active_;
    std::vector<Trace> retiring_;
    const double attack_ = std::pow(.05, 1.0 / 1440);
    const double release_ = std::pow(.001, 1.0 / 19200);
    int first_ = -1;
};

TEST(SympatheticResonator, TransitionResidualUsesIndependentComplexModalState) {
    constexpr int fs = 48000;
    const double gain = std::pow(10.0, -18.0 / 20);
    for (bool toggle : {false, true}) {
        SympatheticResonator effect;
        ASSERT_TRUE(effect.prepare({.enabled = true}));
        effect.setRevision(23);
        ReferenceBank reference;
        int bypass = 960;
        double error = 0;
        for (int n = 0; n < 4 * fs; ++n) {
            if (n == 0 || n == 24000 || n == 24064 || (n >= 24576 && (n - 24576) % 512 == 0)) {
                constexpr int banks[]{45, 57, 69, -1};
                const int start = n == 0       ? 45
                                  : n == 24000 ? 57
                                  : n == 24064 ? 69
                                               : banks[(n - 24576) / 512 % 4];
                effect.updateContext(start >= 0 ? chord(start, n) : HarmonicContextFrame{}, n);
                reference.request(start);
            }
            const bool enabled = !toggle || (n / 4800) % 2 == 0;
            effect.setEnabled(enabled);
            bypass = std::clamp(bypass + (enabled ? 1 : -1), 0, 960);
            const double p = bypass / 960.0;
            const float lhs = n < 2 * fs
                                  ? static_cast<float>(.2 * std::sin(2 * ref::pi * 220 * n / fs) +
                                                       .1 * std::sin(2 * ref::pi * 440 * n / fs))
                                  : 0;
            const float rhs = -lhs;
            float l = 0;
            float r = 0;
            effect.process(&lhs, &rhs, &l, &r, 1);
            const double expected = gain * p * p * (3 - 2 * p) * reference.render(lhs);
            error = std::max({error, std::abs(l - expected), std::abs(r + expected)});
        }
        EXPECT_LE(error, .001);
        RecordProperty(toggle ? "bypass_transition_residual" : "transition_residual",
                       ref::metric(error));
    }
}

TEST(SympatheticResonator, LongExcitationAtMaximumQAndReleaseRemainFinite) {
    constexpr int fs = 48000;
    SympatheticResonator effect;
    ASSERT_TRUE(effect.prepare({.q = 300, .wetGainDb = -12, .enabled = true}));
    effect.setRevision(23);
    auto frame = chord(33, 0);
    frame.activeNoteCount = 1;
    frame.activeNotes[0].endSample = 10 * fs;
    effect.updateContext(frame, 0);
    double lastPeak = 0;
    for (int second = 0; second < 20; ++second) {
        if (second == 10) {
            effect.updateContext({}, 10 * fs);
        }
        double peak = 0;
        bool finite = true;
        for (int n = 0; n < fs; ++n) {
            const float input =
                second < 10 ? static_cast<float>(.5 * std::sin(2 * ref::pi * 55 * n / fs)) : 0;
            const float zero = 0;
            float l = 0;
            float r = 0;
            effect.process(&input, &zero, &l, &r, 1);
            finite = finite && std::isfinite(l) && r == 0;
            peak = std::max(peak, static_cast<double>(std::abs(l)));
        }
        EXPECT_TRUE(finite);
        EXPECT_LE(peak, std::pow(10., -.6));
        if (second >= 11) {
            EXPECT_LE(peak, lastPeak);
        }
        lastPeak = peak;
    }
    EXPECT_EQ(lastPeak, 0);
}

TEST(SympatheticResonator, WetProtectionResponseAndHarmonicDistortion) {
    constexpr int fs = 48000;
    constexpr double f = 440;
    const double gain = std::pow(10.0, -18.0 / 20);
    const ref::Butterworth high(120, fs, true);
    constexpr std::array<int, 4> notes{69, 76, 81, 88};
    constexpr std::array<double, 4> weights{1 / 2.25, .6 / 2.25, .4 / 2.25, .25 / 2.25};
    std::complex<double> response{};
    for (std::size_t i = 0; i < notes.size(); ++i) {
        response += weights[i] * ref::Mode{ref::midi(notes[i]), 160, fs}.response(f);
    }
    response *= high.response(f, fs);
    for (double amplitude : {.001, .1, 1.0}) {
        SympatheticResonator effect;
        ASSERT_TRUE(effect.prepare({.enabled = true}));
        effect.setRevision(23);
        auto frame = chord(69, 0);
        frame.activeNoteCount = 1;
        frame.activeNotes[0].endSample = 2 * fs;
        effect.updateContext(frame, 0);
        std::vector<double> pcm(fs);
        double peakError = 0;
        for (int n = 0; n < 2 * fs; ++n) {
            const double phase = 2 * ref::pi * f * n / fs;
            const float x = static_cast<float>(amplitude * std::sin(phase));
            float l = 0;
            float r = 0;
            effect.process(&x, &x, &l, &r, 1);
            if (n >= fs) {
                pcm[n - fs] = l;
                const double pre = amplitude * std::imag(response * std::polar(1.0, phase));
                peakError = std::max(peakError, std::abs(l - gain * pre / (1 + std::abs(pre))));
            }
        }
        EXPECT_LE(peakError, 1e-5);
        const double fundamental = 2 * std::abs(ref::project(pcm, f, fs)) / fs;
        double distortion = 0;
        for (int h = 2; h <= 15; ++h) {
            distortion += std::norm(ref::project(pcm, h * f, fs) * (2.0 / fs));
        }
        const double gainDb = ref::db(fundamental / (gain * amplitude * std::abs(response)));
        EXPECT_LT(gainDb, 0);
        EXPECT_GE(gainDb, -5);
        EXPECT_LT(std::sqrt(distortion) / fundamental, .2);
        RecordProperty("wet_gain_db_" + std::to_string(amplitude), ref::metric(gainDb));
        RecordProperty("wet_thd_" + std::to_string(amplitude),
                       ref::metric(std::sqrt(distortion) / fundamental));
    }
}

} // namespace
} // namespace dsp::m5
