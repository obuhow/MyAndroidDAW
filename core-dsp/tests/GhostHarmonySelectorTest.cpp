#include "dsp/m5/GhostHarmonySelector.h"

#include "support/HarmonicReturnsReference.h"

#include <gtest/gtest.h>

#include <limits>
#include <set>
#include <tuple>

namespace dsp::m5 {
namespace {

constexpr std::uint64_t kRevision = 15;

struct Scores {
    std::array<GhostCandidate, 4> eligible{};
    GhostCandidate best{};
};

Scores reference(int vocal, int bass, int root, Scale scale, bool sixths) {
    constexpr std::array<int, 12> bassScore{5, -100, 0, 20, 20, 5, -100, 10, 20, 20, 0, -100};
    constexpr std::array<int, 4> intervals{3, 4, 8, 9};
    const std::set<int> key = scale == Scale::Major ? std::set<int>{0, 2, 4, 5, 7, 9, 11}
                                                    : std::set<int>{0, 2, 3, 5, 7, 8, 10};
    Scores result{};
    for (std::size_t i = 0; i < (sixths ? 4u : 2u); ++i) {
        const int interval = intervals[i];
        int folded = vocal + interval;
        while (folded > 84) {
            folded -= 12;
        }
        while (folded < 48) {
            folded += 12;
        }
        const std::size_t bassRelative = static_cast<std::size_t>((folded - bass + 120) % 12);
        if (bassScore[bassRelative] < 0 ||
            (scale != Scale::Unknown && key.count((folded - root) % 12) == 0)) {
            continue;
        }
        const int score = bassScore[bassRelative] + (interval < 8 ? 12 : 10) +
                          (scale == Scale::Unknown ? 0 : 20) -
                          (bassRelative == 0 || bassRelative == 7 ? 10 : 0);
        if (score >= 20) {
            result.eligible[i] = {folded, interval, score};
            if (score > result.best.scoreTenths) {
                result.best = result.eligible[i];
            }
        }
    }
    return result;
}

TEST(GhostHarmonySelector, MatchesIndependentScoresFoldingTiesAndHysteresis) {
    std::set<int> winningIntervals;
    int invalid = 0;
    int ties = 0;
    int retentions = 0;
    int rejectedPrevious = 0;
    for (int vocal = 36; vocal <= 96; ++vocal) {
        for (int bass = 28; bass <= 60; ++bass) {
            for (bool sixths : {false, true}) {
                for (int tonal = -1; tonal < 24; ++tonal) {
                    const Scale scale =
                        tonal < 0 ? Scale::Unknown : (tonal < 12 ? Scale::Major : Scale::Minor);
                    const int root = tonal < 0 ? 0 : tonal % 12;
                    const auto expected = reference(vocal, bass, root, scale, sixths);
                    const auto actual =
                        GhostHarmonySelector::choose(vocal, bass, root, scale, sixths);
                    ASSERT_EQ(actual.midi, expected.best.midi);
                    ASSERT_EQ(actual.interval, expected.best.interval);
                    ASSERT_EQ(actual.scoreTenths, expected.best.scoreTenths);
                    invalid += actual.midi < 0;
                    if (actual.midi >= 0) {
                        winningIntervals.insert(actual.interval);
                    }
                    for (const auto &candidate : expected.eligible) {
                        if (candidate.midi < 0 || candidate.interval == actual.interval) {
                            continue;
                        }
                        ties += candidate.scoreTenths == actual.scoreTenths;
                        const auto held = GhostHarmonySelector::choose(vocal, bass, root, scale,
                                                                       sixths, candidate);
                        const bool within = actual.scoreTenths - candidate.scoreTenths <= 5;
                        ASSERT_EQ(held.interval, within ? candidate.interval : actual.interval);
                        retentions += within;
                        rejectedPrevious += !within;
                    }
                }
            }
        }
    }
    EXPECT_EQ(winningIntervals, (std::set<int>{3, 4, 8, 9}));
    EXPECT_GT(invalid, 0);
    EXPECT_GT(ties, 0);
    EXPECT_GT(retentions, 0);
    EXPECT_GT(rejectedPrevious, 0);
    EXPECT_EQ(GhostHarmonySelector::choose(96, 48, 0, Scale::Unknown, false).midi, 75);
}

ModulationFrame vocalAt(std::int64_t sample, int midi = 60, float confidence = .8f) {
    ModulationFrame vocal{};
    vocal.frameIndex = sample;
    vocal.revision = kRevision;
    vocal.midiNote = midi;
    vocal.freqHz = static_cast<float>(harmonic_reference::midi(midi));
    vocal.pitchConfidence = confidence;
    vocal.vocalEnvelope = .6f;
    vocal.voiced = true;
    vocal.validFlags = ModulationFrame::ValidPitch | ModulationFrame::ValidEnvelope;
    return vocal;
}

HarmonicContextFrame contextAt(std::int64_t sample, int bass = 48) {
    HarmonicContextFrame context{};
    context.frameIndex = sample;
    context.revision = kRevision;
    context.bassMidiNote = bass;
    context.validFlags = HarmonicContextFrame::ValidBass;
    return context;
}

TEST(GhostHarmonySelector, AcquiresAtExactSustainAndRejectsSubthresholdConfidence) {
    for (int rate : {44100, 48000}) {
        GhostHarmonySelector selector;
        ASSERT_TRUE(selector.prepare({rate}));
        selector.setRevision(kRevision);
        const int threshold = rate * 15 / 100;
        for (const float confidence : {std::nextafter(.8f, 0.0f), .8f}) {
            selector.reset();
            for (int sample = 0; sample <= threshold; ++sample) {
                if (sample % 512 == 0) {
                    selector.updateVocal(vocalAt(sample, 60, confidence), sample, 512);
                    selector.updateContext(contextAt(sample), sample, sample + 512);
                }
                const auto command = selector.tick(sample);
                EXPECT_EQ(command.candidate.midi,
                          sample == threshold && confidence == .8f ? 63 : -1);
            }
        }
    }
}

TEST(GhostHarmonySelector, AuthoredSustainRoundsUpAndEtIgnoresFilteredCenter) {
    GhostHarmonySelector selector;
    EXPECT_FALSE(selector.prepare({.minSustainMs = 149}));
    ASSERT_TRUE(selector.prepare({.sampleRate = 44100, .minSustainMs = 151}));
    selector.setRevision(kRevision);
    constexpr int firstEligible = 6660; // ceil(44100 * 151 / 1000)
    for (int sample = 0; sample <= firstEligible; ++sample) {
        if (sample % 512 == 0) {
            selector.updateVocal(vocalAt(sample), sample, 512, {kRevision, 60, 17, true});
            selector.updateContext(contextAt(sample), sample, sample + 512);
        }
        const auto command = selector.tick(sample);
        EXPECT_EQ(command.candidate.midi, sample == firstEligible ? 63 : -1);
        EXPECT_DOUBLE_EQ(command.correctionCents, 0);
    }
}

TEST(GhostHarmonySelector, RecipeRestrictsCandidatesBeforeScoringAndRetention) {
    using Selector = GhostHarmonySelector;
    const auto minor = Selector::choose(60, 48, 0, Scale::Unknown, true, {}, 1 << 3);
    EXPECT_EQ(minor.interval, 3);
    EXPECT_EQ(Selector::choose(60, 48, 0, Scale::Unknown, true, minor, 1 << 4).interval, 4);
    EXPECT_EQ(Selector::choose(60, 48, 0, Scale::Minor, true, minor, 1 << 4).midi, -1);
    EXPECT_EQ(
        Selector::choose(60, 48, 0, Scale::Unknown, true, minor, (1 << 8) | (1 << 9)).interval, 8);
    EXPECT_EQ(Selector::choose(60, 48, 0, Scale::Unknown, false, minor, (1 << 8) | (1 << 9)).midi,
              -1);
    EXPECT_EQ(Selector::choose(60, 48, 0, Scale::Unknown, true, minor, 0).midi, -1);
    Selector selector;
    EXPECT_FALSE(selector.prepare({.intervalMask = 1 << 7}));
}

TEST(GhostHarmonySelector, StaleMissingNonfiniteAndMismatchedInputsCannotSustain) {
    for (int failure = 0; failure < 8; ++failure) {
        GhostHarmonySelector selector;
        ASSERT_TRUE(selector.prepare({}));
        selector.setRevision(kRevision);
        for (int sample = 0; sample <= 7200; ++sample) {
            if (sample % 512 == 0) {
                const bool bad = sample == 4096;
                auto vocal = vocalAt(sample);
                auto context = contextAt(sample);
                if (bad && failure == 0) {
                    vocal.frameIndex -= 512;
                }
                if (bad && failure == 1) {
                    context.validFlags = 0;
                }
                if (bad && failure == 2) {
                    ++context.revision;
                }
                if (bad && failure == 3) {
                    vocal.freqHz = std::numeric_limits<float>::infinity();
                }
                if (bad && failure == 4) {
                    vocal.centsDeviation = std::numeric_limits<float>::quiet_NaN();
                }
                if (bad && failure == 5) {
                    vocal.pitchConfidence = std::numeric_limits<float>::quiet_NaN();
                }
                if (!(bad && failure == 6)) {
                    selector.updateVocal(vocal, sample, 512);
                }
                if (!(bad && failure == 7)) {
                    selector.updateContext(context, sample, sample + 512);
                }
            }
            ASSERT_EQ(selector.tick(sample).candidate.midi, -1);
        }
    }
}

TEST(GhostHarmonySelector, NoteAndRevisionChangesAndStableJiResidual) {
    GhostHarmonySelector selector;
    ASSERT_TRUE(selector.prepare({.justIntonation = true}));
    selector.setRevision(kRevision);
    GhostCommand command{};
    for (int sample = 0; sample <= 7200; ++sample) {
        if (sample % 512 == 0) {
            selector.updateVocal(vocalAt(sample), sample, 512, {kRevision, 60, 17, true});
            selector.updateContext(contextAt(sample), sample, sample + 512);
        }
        command = selector.tick(sample);
    }
    ASSERT_EQ(command.candidate.interval, 3);
    EXPECT_NEAR(command.correctionCents, 1200 * std::log2(1.2) - 300 + 17, 1e-12);
    selector.updateContext(contextAt(7201, 49), 7201, 7713);
    EXPECT_EQ(selector.tick(7201).candidate.interval,
              reference(60, 49, 0, Scale::Unknown, true).best.interval);
    selector.updateVocal(vocalAt(7202, 61), 7202, 512);
    EXPECT_EQ(selector.tick(7202).candidate.midi, -1);
    selector.setRevision(kRevision + 1);
    selector.updateContext(contextAt(7203), 7203, 7715);
    EXPECT_EQ(selector.tick(7203).candidate.midi, -1);

    selector.setRevision(kRevision);
    for (const auto &center : {GhostHarmonySelector::TuningCenter{kRevision, 60, 100, true},
                               GhostHarmonySelector::TuningCenter{kRevision, 60, -100, true},
                               GhostHarmonySelector::TuningCenter{kRevision + 1, 60, 17, true}}) {
        selector.reset();
        for (int sample = 0; sample <= 7200; ++sample) {
            if (sample % 512 == 0) {
                selector.updateVocal(vocalAt(sample), sample, 512, center);
                selector.updateContext(contextAt(sample), sample, sample + 512);
            }
            command = selector.tick(sample);
        }
        ASSERT_EQ(command.candidate.interval, 3);
        const double expected = center.revision == kRevision
                                    ? std::copysign(50.0, center.residualCents)
                                    : 1200 * std::log2(1.2) - 300;
        EXPECT_NEAR(command.correctionCents, expected, 1e-12);
    }
}

} // namespace
} // namespace dsp::m5
