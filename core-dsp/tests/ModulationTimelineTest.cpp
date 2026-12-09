#include "dsp/m5/ModulationTimeline.h"
#include "dsp/m5/M5Control.h"
#include "dsp/m5/M5FeatureExtractor.h"

#pragma GCC diagnostic ignored "-Wunused-variable"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include <gtest/gtest.h>

using namespace dsp::m5;

static ModulationFrame makeFrame(int64_t ts, uint64_t rev = 1) {
    ModulationFrame f = ModulationFrame::neutral();
    f.frameIndex = ts;
    f.revision = rev;
    return f;
}

TEST(ModulationTimelineTest, EmptyTimeline) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 0;
    auto tl = ModulationTimeline::fromFrames(cfg, {});
    EXPECT_TRUE(tl.valid());
    EXPECT_TRUE(tl.empty());
    TimelineReader r(tl, 1);
    auto f = r.read(0);
    EXPECT_EQ(f.frameIndex, ModulationFrame::neutral().frameIndex);
    EXPECT_EQ(f.validFlags, 0u);
    EXPECT_FALSE(r.hasApplicableFrame(0));
}

TEST(ModulationTimelineTest, FirstValidTimestamp) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2049;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1)};
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    ASSERT_TRUE(tl.valid());
    TimelineReader r(tl, 1);
    EXPECT_FALSE(r.hasApplicableFrame(2047));
    EXPECT_TRUE(r.hasApplicableFrame(2048));
    EXPECT_EQ(r.read(2048).frameIndex, 2048);
}

TEST(ModulationTimelineTest, ExactHopBoundary) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2561;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1), makeFrame(2560, 1)};
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    ASSERT_TRUE(tl.valid());
    TimelineReader r(tl, 1);
    EXPECT_EQ(r.read(2559).frameIndex, 2048);
    EXPECT_EQ(r.read(2560).frameIndex, 2560);
}

TEST(ModulationTimelineTest, OneSampleBeforeBoundary) {
    int N = 2048, H = 512;
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = N + H;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1), makeFrame(2560, 1)};
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    TimelineReader r(tl, 1);
    EXPECT_EQ(r.read(2559).frameIndex, 2048);
}

TEST(ModulationTimelineTest, OneSampleAfterBoundary) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2562;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1), makeFrame(2560, 1)};
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    TimelineReader r(tl, 1);
    EXPECT_EQ(r.read(2561).frameIndex, 2560);
}

TEST(ModulationTimelineTest, NoFutureFrameSelection) {
    int N = 2048, H = 512;
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = N + H + 10;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1), makeFrame(2560, 1)};
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    TimelineReader r(tl, 1);
    EXPECT_EQ(r.read(2048).frameIndex, 2048); // not 2560
    EXPECT_EQ(r.read(2049).frameIndex, 2048);
}

TEST(ModulationTimelineTest, LastValidSourceSample) {
    int N = 2048, H = 512;
    int L = 2048 + 512; // 2560
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = L;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1), makeFrame(2560, 1)};
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    TimelineReader r(tl, 1);
    // last valid source sample L-1 = 2559 => frame 2048; L=2560 => sample>=L neutral, so sample
    // L-1=2559 last with frame 2048; sample 2560? sample>=L (2560>=2560) neutral.
    EXPECT_EQ(r.read(2559).frameIndex, 2048);
}

TEST(ModulationTimelineTest, EndExclusiveSourceLength) {
    int N = 2048, H = 512;
    int L = 2560;
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = L;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1), makeFrame(2560, 1)};
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    TimelineReader r(tl, 1);
    EXPECT_FALSE(r.hasApplicableFrame(L)); // sample >= L neutral
}

TEST(ModulationTimelineTest, NegativeSampleIndex) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2048;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1)};
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    TimelineReader r(tl, 1);
    EXPECT_EQ(r.read(-1).frameIndex, ModulationFrame::neutral().frameIndex);
    EXPECT_FALSE(r.hasApplicableFrame(-1));
}

TEST(ModulationTimelineTest, LargeInt64SampleIndex) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2048;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1)};
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    TimelineReader r(tl, 1);
    EXPECT_EQ(r.read(INT64_MAX).frameIndex, ModulationFrame::neutral().frameIndex);
}

TEST(ModulationTimelineTest, RevisionMismatch) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2048;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1)};
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    TimelineReader r(tl, 2); // expected 2
    EXPECT_EQ(r.read(2048).frameIndex, ModulationFrame::neutral().frameIndex);
    EXPECT_FALSE(r.hasApplicableFrame(2048));
}

TEST(ModulationTimelineTest, RevisionZeroRejection) {
    ModulationTimeline::Config cfg;
    cfg.revision = 0;
    cfg.sourceLength = 2048;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 0)};
    auto res = ModulationTimeline::create(cfg, frames);
    EXPECT_FALSE(res.ok);
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    EXPECT_FALSE(tl.valid());
}

TEST(ModulationTimelineTest, InvalidFrameCount) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2048;
    // provide 0 frames but expected 1
    auto res = ModulationTimeline::create(cfg, {});
    EXPECT_FALSE(res.ok);
    // provide 2 frames
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1), makeFrame(2560, 1)};
    cfg.sourceLength = 2048; // expected 1
    auto res2 = ModulationTimeline::create(cfg, frames);
    EXPECT_FALSE(res2.ok);
}

TEST(ModulationTimelineTest, DuplicateTimestamp) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2048;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1), makeFrame(2048, 1)};
    cfg.sourceLength = 2560; // expected 2
    auto res = ModulationTimeline::create(cfg, frames);
    EXPECT_FALSE(res.ok);
}

TEST(ModulationTimelineTest, NonmonotonicTimestamp) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2560;
    std::vector<ModulationFrame> frames = {makeFrame(2560, 1), makeFrame(2048, 1)};
    auto res = ModulationTimeline::create(cfg, frames);
    EXPECT_FALSE(res.ok);
}

TEST(ModulationTimelineTest, IncorrectHop) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2560;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1), makeFrame(2048 + 256, 1)};
    auto res = ModulationTimeline::create(cfg, frames);
    EXPECT_FALSE(res.ok);
}

TEST(ModulationTimelineTest, NonfiniteFrameRejection) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2048;
    ModulationFrame f = makeFrame(2048, 1);
    f.vocalEnvelope = std::nanf("");
    std::vector<ModulationFrame> frames = {f};
    auto res = ModulationTimeline::create(cfg, frames);
    EXPECT_FALSE(res.ok);
}

TEST(ModulationTimelineTest, InconsistentFrameRevision) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2048;
    std::vector<ModulationFrame> frames = {makeFrame(2048, 2)};
    auto res = ModulationTimeline::create(cfg, frames);
    EXPECT_FALSE(res.ok);
}

TEST(ModulationTimelineTest, StorageBudgetRejection) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2048;
    cfg.storageBudgetBytes = 1; // too small
    std::vector<ModulationFrame> frames = {makeFrame(2048, 1)};
    auto res = ModulationTimeline::create(cfg, frames);
    EXPECT_FALSE(res.ok);
}

TEST(ModulationTimelineTest, ArbitraryBackwardSeek) {
    int N = 2048, H = 512;
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = N + 3 * H;
    std::vector<ModulationFrame> frames;
    for (int i = 0; i < 4; ++i)
        frames.push_back(makeFrame(N + i * H, 1));
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    ASSERT_TRUE(tl.valid());
    TimelineReader r(tl, 1);
    EXPECT_EQ(r.read(3000).frameIndex, 2560);
    EXPECT_EQ(r.read(2048).frameIndex, 2048);
    EXPECT_EQ(r.read(3000).frameIndex, 2560);
}

TEST(ModulationTimelineTest, RandomOrderLookup) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 3585;
    std::vector<ModulationFrame> frames;
    for (int i = 0; i < 4; ++i)
        frames.push_back(makeFrame(2048 + i * 512, 1));
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    TimelineReader r(tl, 1);
    std::vector<int64_t> samples = {2048, 2300, 2600, 3100, 3584};
    std::vector<int64_t> expected = {2048, 2048, 2560, 3072, 3584};
    for (size_t i = 0; i < samples.size(); ++i) {
        EXPECT_EQ(r.read(samples[i]).frameIndex, expected[i]);
    }
}

TEST(ModulationTimelineTest, NextControlBoundary) {
    int N = 2048, H = 512;
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = N + 3 * H;
    std::vector<ModulationFrame> frames;
    for (int i = 0; i < 4; ++i)
        frames.push_back(makeFrame(N + i * H, 1));
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    TimelineReader r(tl, 1);
    EXPECT_EQ(r.nextBoundary(0), 2048);
    EXPECT_EQ(r.nextBoundary(2047), 2048);
    EXPECT_EQ(r.nextBoundary(2048), 2560);
    EXPECT_EQ(r.nextBoundary(2049), 2560);
    EXPECT_EQ(r.nextBoundary(2559), 2560);
}

TEST(ModulationTimelineTest, InvalidPitchDoesNotResurrect) {
    int N = 2048, H = 512;
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = N + H;
    ModulationFrame f1 = makeFrame(N, 1);
    f1.validFlags = ModulationFrame::ValidPitch;
    f1.midiNote = 69;
    ModulationFrame f2 = makeFrame(N + H, 1);
    f2.validFlags = 0;
    f2.midiNote = -1; // invalid pitch
    std::vector<ModulationFrame> frames = {f1, f2};
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    TimelineReader r(tl, 1);
    // reading at second frame returns invalid pitch, not first
    auto f = r.read(N + H);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidPitch);
    EXPECT_EQ(f.midiNote, -1);
}

TEST(ModulationTimelineTest, DeterministicRepeatedAnalysis) {
    // Build two identical timelines, compare frame fields
    int N = 2048;
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = N;
    ModulationFrame f = makeFrame(N, 1);
    f.vocalEnvelope = 0.37f;
    auto tl1 = ModulationTimeline::fromFrames(cfg, {f});
    auto tl2 = ModulationTimeline::fromFrames(cfg, {f});
    ASSERT_TRUE(tl1.valid());
    ASSERT_TRUE(tl2.valid());
    EXPECT_EQ(tl1.frame(0).vocalEnvelope, tl2.frame(0).vocalEnvelope);
    EXPECT_EQ(tl1.frame(0).frameIndex, tl2.frame(0).frameIndex);
}

TEST(ModulationTimelineTest, BlockPartitionInvariance) {
    const int N = 2048, H = 512;
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 3585;
    std::vector<ModulationFrame> frames;
    for (int i = 0; i < 4; ++i) {
        ModulationFrame f = makeFrame(N + i * H, 1);
        f.validFlags = ModulationFrame::ValidEnvelope;
        if (i % 2 == 0)
            f.validFlags |= ModulationFrame::ValidPitch;
        frames.push_back(f);
    }
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    ASSERT_TRUE(tl.valid());
    TimelineReader r(tl, 1);
    const int L = (int)tl.sourceLength();
    // reference per-sample selection
    std::vector<int64_t> refIdx(L);
    std::vector<uint32_t> refFlags(L);
    for (int s = 0; s < L; ++s) {
        auto f = r.read(s);
        refIdx[s] = f.frameIndex;
        refFlags[s] = f.validFlags;
    }
    std::vector<int> blockSizes = {1, 64, 128, 256, 511, 512, 1024, 4096};
    // irregular
    std::vector<int> irregular = {3, 7, 13, 100, 257, 511, 999};
    for (int bs : blockSizes) {
        std::vector<int64_t> gotIdx(L);
        std::vector<uint32_t> gotFlags(L);
        int s = 0;
        while (s < L) {
            int next = std::min(s + bs, L);
            int b = r.nextBoundary(s);
            if (b > s && b < next)
                next = (int)b;
            for (int x = s; x < next; ++x) {
                auto f = r.read(x);
                gotIdx[x] = f.frameIndex;
                gotFlags[x] = f.validFlags;
            }
            s = next;
        }
        for (int x = 0; x < L; ++x) {
            EXPECT_EQ(gotIdx[x], refIdx[x]) << "bs=" << bs << " sample=" << x;
            EXPECT_EQ(gotFlags[x], refFlags[x]) << "bs=" << bs << " sample=" << x;
        }
    }
    // irregular partition over whole range
    {
        std::vector<int64_t> gotIdx(L);
        std::vector<uint32_t> gotFlags(L);
        int s = 0;
        size_t ri = 0;
        while (s < L) {
            int bs = irregular[ri % irregular.size()];
            ri++;
            int next = std::min(s + bs, L);
            int b = r.nextBoundary(s);
            if (b > s && b < next)
                next = (int)b;
            for (int x = s; x < next; ++x) {
                auto f = r.read(x);
                gotIdx[x] = f.frameIndex;
                gotFlags[x] = f.validFlags;
            }
            s = next;
        }
        for (int x = 0; x < L; ++x) {
            EXPECT_EQ(gotIdx[x], refIdx[x]);
            EXPECT_EQ(gotFlags[x], refFlags[x]);
        }
    }
    // seek/restart scenarios
    {
        // random seeks
        std::vector<int> seeks = {0, 2048, 2300, 3000, 3584, 100};
        for (int sk : seeks) {
            auto f = r.read(sk);
            if (sk >= 0 && sk < L) {
                EXPECT_EQ(f.frameIndex, refIdx[sk]);
            }
        }
    }
}

TEST(ModulationTimelineTest, CausalityFuturePcm) {
    // Feature-level causality: changing future samples beyond window doesn't change earlier frame.
    // Tested via feature extractor: two inputs differing only after first window.
    int N = 2048, total = 4096;
    std::vector<float> a(total, 0.0f), b(total, 0.0f);
    for (int i = 0; i < total; ++i) {
        a[i] = 0.3f * std::sin(2 * 3.14159f * 440 * i / 48000);
        b[i] = a[i];
    }
    // alter future beyond first window
    for (int i = N + 100; i < total; ++i)
        b[i] = 0.9f;
    M5FeatureExtractor ext;
    auto tla = ext.extract(1, a.data(), a.size(), a.data(), a.size());
    auto tlb = ext.extract(1, b.data(), b.size(), b.data(), b.size());
    ASSERT_TRUE(tla.valid());
    ASSERT_TRUE(tlb.valid());
    // first frame identical
    EXPECT_EQ(tla.frame(0).vocalEnvelope, tlb.frame(0).vocalEnvelope);
    EXPECT_EQ(tla.frame(0).validFlags, tlb.frame(0).validFlags);
}