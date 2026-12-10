#include "dsp/m5/HarmonicContextTimeline.h"

#include <gtest/gtest.h>

#include <limits>
#include <utility>

namespace dsp::m5 {
namespace {

constexpr HarmonicContextTimeline::Config kConfig{1000, 9217, 21};

std::vector<HarmonicContextFrame> fixtures() {
    std::vector<HarmonicContextFrame> frames(3);
    for (std::size_t i = 0; i < frames.size(); ++i) {
        auto &frame = frames[i];
        frame.frameIndex = 9192 + 512 * static_cast<std::int64_t>(i);
        frame.revision = 21;
        frame.validFlags = HarmonicContextFrame::ValidActiveNotes |
                           HarmonicContextFrame::ValidBass | HarmonicContextFrame::ValidKey;
        frame.scale = Scale::Minor;
        frame.activeNotes[0] = {60 + static_cast<int>(i), 0.8f, frame.frameIndex, 10217};
        frame.activeNoteCount = 1;
        frame.bassMidiNote = 36;
    }
    return frames;
}

TEST(HarmonicContextTimeline, LookupUsesCausalHopAndRevisionAcrossSeeks) {
    const auto timeline = HarmonicContextTimeline::create(kConfig, fixtures());
    ASSERT_TRUE(timeline);
    EXPECT_EQ(timeline->read(10216, 21).activeNotes[0].midiNote, 62);
    EXPECT_EQ(timeline->read(9191, 21).validFlags, 0u);
    EXPECT_EQ(timeline->read(9703, 21).activeNotes[0].midiNote, 60);
    EXPECT_EQ(timeline->read(9704, 21).activeNotes[0].midiNote, 61);
    EXPECT_EQ(timeline->read(9192, 21).activeNotes[0].midiNote, 60);
    EXPECT_EQ(timeline->read(10217, 21).validFlags, 0u);
    EXPECT_EQ(timeline->read(9704, 22).validFlags, 0u);
    EXPECT_EQ(timeline->read(-1, 21).validFlags, 0u);
    EXPECT_EQ(timeline->storageBytes(), 3 * sizeof(HarmonicContextFrame));
}

TEST(HarmonicContextTimeline, RejectsInvalidGeometryRevisionAndNotes) {
    auto config = kConfig;
    config.storageBudgetBytes = 3 * sizeof(HarmonicContextFrame) - 1;
    EXPECT_FALSE(HarmonicContextTimeline::frameCountFor(config));
    config = kConfig;
    config.sourceLength = std::numeric_limits<std::int64_t>::max();
    EXPECT_FALSE(HarmonicContextTimeline::frameCountFor(config));
    config = kConfig;
    config.revision = 0;
    EXPECT_FALSE(HarmonicContextTimeline::frameCountFor(config));

    auto frames = fixtures();
    frames[1].frameIndex++;
    EXPECT_FALSE(HarmonicContextTimeline::create(kConfig, std::move(frames)));
    frames = fixtures();
    frames[1].revision++;
    EXPECT_FALSE(HarmonicContextTimeline::create(kConfig, std::move(frames)));
    frames = fixtures();
    frames[1].activeNoteCount = 9;
    EXPECT_FALSE(HarmonicContextTimeline::create(kConfig, std::move(frames)));
    frames = fixtures();
    frames[1].activeNotes[0].confidence = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(HarmonicContextTimeline::create(kConfig, std::move(frames)));
}

TEST(HarmonicContextTimeline, StorageBudgetAndExclusiveSourceEnd) {
    constexpr HarmonicContextTimeline::Config minute{0, 2880000, 1};
    EXPECT_EQ(sizeof(HarmonicContextFrame), 224u);
    EXPECT_EQ(HarmonicContextTimeline::frameCountFor(minute), 5609u);
    const auto empty = HarmonicContextTimeline::create({0, 8192, 1}, {});
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->storageBytes(), 0u);
    EXPECT_EQ(empty->read(8192, 1).validFlags, 0u);
}

} // namespace
} // namespace dsp::m5
