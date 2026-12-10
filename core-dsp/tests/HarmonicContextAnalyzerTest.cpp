#include "dsp/m5/HarmonicContextAnalyzer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <string_view>

namespace dsp::m5 {
namespace {

constexpr int kLength = 48000;
constexpr HarmonicContextAnalyzer::Config kConfig{0, 21};

struct Tone {
    int note;
    double amplitude;
    std::vector<double> harmonics{1};
    double cents = 0;
};

std::vector<float> synth(std::initializer_list<Tone> tones, std::size_t length = kLength,
                         std::size_t start = 0, std::size_t end = kLength) {
    std::vector<float> pcm(length);
    for (std::size_t i = start; i < std::min(end, length); ++i) {
        double y = 0;
        for (const auto &tone : tones) {
            const double semitones = tone.note - 69 + tone.cents / 100;
            const double cycles = 440 * std::pow(2.0, semitones / 12) * i / 48000;
            for (std::size_t h = 0; h < tone.harmonics.size(); ++h) {
                y += tone.amplitude * tone.harmonics[h] *
                     std::sin(2 * std::numbers::pi * (h + 1) * cycles);
            }
        }
        pcm[i] = static_cast<float>(y);
    }
    return pcm;
}

std::vector<float> noise() {
    std::vector<float> pcm(kLength);
    std::uint32_t state = 0xC0FFEE;
    for (auto &sample : pcm) {
        state = 1664525u * state + 1013904223u;
        sample = static_cast<float>(0.02 * (2.0 * state / 4294967295.0 - 1.0));
    }
    return pcm;
}

std::vector<int> notes(const HarmonicContextFrame &frame) {
    std::vector<int> midi;
    if (frame.validFlags & HarmonicContextFrame::ValidActiveNotes) {
        for (std::size_t i = 0; i < frame.activeNoteCount; ++i) {
            EXPECT_GE(frame.activeNotes[i].confidence, 0.5f);
            EXPECT_LE(frame.activeNotes[i].confidence, 1.0f);
            midi.push_back(frame.activeNotes[i].midiNote);
        }
    }
    return midi;
}

void expectSustained(std::string_view label, const std::vector<float> &pcm,
                     const std::vector<int> &expected) {
    SCOPED_TRACE(label);
    const auto timeline = HarmonicContextAnalyzer::analyze(kConfig, pcm);
    ASSERT_TRUE(timeline);
    EXPECT_TRUE(notes(timeline->read(9215, 21)).empty());
    const auto &acquired = timeline->read(9216, 21);
    EXPECT_EQ(notes(acquired), expected);
    for (std::int64_t s = 9216; s < kLength; s += 512) {
        const auto &frame = timeline->read(s, 21);
        EXPECT_EQ(notes(frame), expected) << s;
        if (notes(frame) != expected) {
            break;
        }
        EXPECT_EQ(frame.activeNotes[0].startSample, 9216);
        EXPECT_EQ(frame.activeNotes[0].endSample, std::min<std::int64_t>(s + 512, kLength));
    }
}

TEST(HarmonicContextAnalyzer, ResolvesSingleNotesChordsOpenFifthsAndDetuning) {
    for (int midi : {36, 57, 69, 84, 96}) {
        expectSustained("single", synth({{midi, .2}}), {midi});
    }
    expectSustained("major", synth({{60, .12}, {64, .12}, {67, .12}}), {60, 64, 67});
    expectSustained("minor", synth({{60, .12}, {63, .12}, {67, .12}}), {60, 63, 67});
    expectSustained("open fifth", synth({{48, .14}, {55, .14}}), {48, 55});
    expectSustained("close", synth({{69, .14}, {70, .14}}), {69, 70});
    expectSustained("detuned", synth({{60, .12, {1}, -27}, {64, .12, {1}, 24}}), {60, 64});
    expectSustained("unequal", synth({{60, .3}, {64, .026}, {67, .09}}), {60, 64, 67});
}

TEST(HarmonicContextAnalyzer, DistinguishesOctavesAndSuppressesHarmonicDuplicates) {
    expectSustained("detuned octaves", synth({{69, .16}, {81, .12, {1}, 30}}), {69, 81});
    expectSustained("rich", synth({{48, .2, {1, .8, .5, .35, .25, .15}}}), {48});
    expectSustained("missing fundamental", synth({{48, .2, {0, 1, .8, .62, .48, .35}}}), {48});
    const auto cotuned = HarmonicContextAnalyzer::analyze(kConfig, synth({{69, .16}, {81, .12}}));
    ASSERT_TRUE(cotuned);
    const auto unresolvedOctave = notes(cotuned->read(24000, 21));
    EXPECT_TRUE(unresolvedOctave.empty() || unresolvedOctave == std::vector<int>{69});
    const auto close = HarmonicContextAnalyzer::analyze(kConfig, synth({{36, .14}, {37, .14}}));
    ASSERT_TRUE(close);
    // Unresolved fixture is excluded from recognition metrics.
    for (int t = 8192; t < kLength; t += 512) {
        for (int note : notes(close->read(t, 21))) {
            EXPECT_TRUE(note == 36 || note == 37) << "phantom MIDI " << note << " at " << t;
        }
    }
    EXPECT_EQ(close->read(24000, 21).validFlags & HarmonicContextFrame::ValidBass, 0u);
}

TEST(HarmonicContextAnalyzer, BassRequiresIndependentCredibleInputAndKeyIsManual) {
    const auto keys = synth({{60, .12}, {64, .12}, {67, .12}});
    auto config = kConfig;
    config.keyRoot = 9;
    config.scale = Scale::Minor;
    const auto bass = HarmonicContextAnalyzer::analyze(config, keys, synth({{36, .25}}));
    ASSERT_TRUE(bass);
    EXPECT_EQ(bass->read(9216, 21).bassMidiNote, 36);
    EXPECT_EQ(bass->read(9216, 21).validFlags, HarmonicContextFrame::ValidBass |
                                                   HarmonicContextFrame::ValidActiveNotes |
                                                   HarmonicContextFrame::ValidKey);
    EXPECT_EQ(bass->read(9216, 21).scale, Scale::Minor);
    EXPECT_EQ(bass->read(9216, 21).keyRoot, 9);
    for (const auto &input : {std::vector<float>{}, noise()}) {
        const auto timeline = HarmonicContextAnalyzer::analyze(kConfig, keys, input);
        ASSERT_TRUE(timeline);
        EXPECT_EQ(timeline->read(24000, 21).bassMidiNote, -1);
        EXPECT_EQ(timeline->read(24000, 21).validFlags, HarmonicContextFrame::ValidActiveNotes);
    }
}

TEST(HarmonicContextAnalyzer, SilenceNoiseAndSampleIndexedOnsetRelease) {
    for (const auto &pcm : {std::vector<float>(kLength), noise()}) {
        const auto timeline = HarmonicContextAnalyzer::analyze(kConfig, pcm);
        ASSERT_TRUE(timeline);
        for (int s = 8192; s < kLength; s += 512) {
            EXPECT_EQ(timeline->read(s, 21).validFlags, 0u);
        }
    }
    const auto timeline =
        HarmonicContextAnalyzer::analyze(kConfig, synth({{60, .2}}, 96000, 12000, 48000));
    ASSERT_TRUE(timeline);
    EXPECT_TRUE(notes(timeline->read(12000, 21)).empty());
    EXPECT_EQ(notes(timeline->read(12000 + 9727, 21)), std::vector<int>{60});
    EXPECT_EQ(notes(timeline->read(47999, 21)), std::vector<int>{60});
    EXPECT_TRUE(notes(timeline->read(48000 + 9727, 21)).empty());
    int first = -1;
    int released = -1;
    for (int t = 8192; t < 96000; t += 512) {
        const auto recovered = notes(timeline->read(t, 21));
        if (recovered == std::vector<int>{60} && first == -1) {
            first = t;
        }
        if (t > 48000 && recovered.empty()) {
            released = t;
            break;
        }
    }
    EXPECT_GE(first, 12000);
    EXPECT_GE(released, 48000);
    RecordProperty("acquisition_sample", first);
    RecordProperty("release_sample", released);
}

TEST(HarmonicContextAnalyzer, UnrepresentablePolyphonyIsRejectedRatherThanTruncated) {
    auto pcm = synth(
        {{64, .12}, {65, .12}, {66, .12}, {67, .12}, {68, .12}, {69, .12}, {70, .12}, {71, .12}});
    const auto eight = HarmonicContextAnalyzer::analyze(kConfig, pcm);
    ASSERT_TRUE(eight);
    EXPECT_EQ(notes(eight->read(24000, 21)), (std::vector<int>{64, 65, 66, 67, 68, 69, 70, 71}));
    const auto ninth = synth({{72, .12}});
    for (std::size_t i = 0; i < pcm.size(); ++i) {
        pcm[i] += ninth[i];
    }
    const auto over = HarmonicContextAnalyzer::analyze(kConfig, pcm);
    ASSERT_TRUE(over);
    EXPECT_EQ(over->read(24000, 21).validFlags & HarmonicContextFrame::ValidActiveNotes, 0u);
}

TEST(HarmonicContextAnalyzer, ReplacesNonfiniteSamplesAndIgnoresFuturePcm) {
    auto pcm = synth({{69, .2}});
    pcm[137] = 0;
    pcm[9000] = 0;
    auto altered = pcm;
    altered[137] = std::numeric_limits<float>::quiet_NaN();
    altered[9000] = std::numeric_limits<float>::infinity();
    const auto random = noise();
    std::copy(random.begin() + 16384, random.end(), altered.begin() + 16384);
    const auto original = HarmonicContextAnalyzer::analyze(kConfig, pcm);
    const auto changed = HarmonicContextAnalyzer::analyze(kConfig, altered);
    ASSERT_TRUE(original);
    ASSERT_TRUE(changed);
    for (int t = 8192; t <= 16384; t += 512) {
        const auto &a = original->read(t, 21);
        const auto &b = changed->read(t, 21);
        ASSERT_EQ(a.activeNoteCount, b.activeNoteCount);
        EXPECT_EQ(a.validFlags, b.validFlags);
        EXPECT_EQ(notes(a), notes(b));
        for (std::size_t i = 0; i < a.activeNoteCount; ++i) {
            EXPECT_EQ(a.activeNotes[i].confidence, b.activeNotes[i].confidence);
            EXPECT_EQ(a.activeNotes[i].startSample, b.activeNotes[i].startSample);
            EXPECT_EQ(a.activeNotes[i].endSample, b.activeNotes[i].endSample);
        }
    }
    EXPECT_TRUE(notes(changed->read(40000, 21)).empty());
    EXPECT_EQ(original->read(16384, 22).validFlags, 0u);
}

} // namespace
} // namespace dsp::m5
