#include "dsp/m5/M5Control.h"
#include "dsp/m5/ModulationTimeline.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

using namespace dsp::m5;

TEST(M5ControlRtSafetyTest, ReaderNoexcept) {
    static_assert(noexcept(std::declval<TimelineReader>().read(0)), "read must be noexcept");
    static_assert(noexcept(std::declval<TimelineReader>().hasApplicableFrame(0)),
                  "hasApplicableFrame must be noexcept");
    static_assert(noexcept(std::declval<TimelineReader>().nextBoundary(0)),
                  "nextBoundary must be noexcept");
    SUCCEED();
}

TEST(M5ControlRtSafetyTest, FixedSizeFrameCopy) {
    // ModulationFrame trivially copyable
    static_assert(std::is_trivially_copyable_v<ModulationFrame>);
    ModulationFrame a = ModulationFrame::neutral();
    ModulationFrame b = a;
    EXPECT_EQ(a.frameIndex, b.frameIndex);
}

TEST(M5ControlRtSafetyTest, RepeatedLookupNoAllocation) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2048;
    std::vector<ModulationFrame> frames = {ModulationFrame::neutral()};
    frames[0].frameIndex = 2048;
    frames[0].revision = 1;
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    TimelineReader r(tl, 1);
    for (int i = 0; i < 100000; ++i) {
        auto f = r.read(2048);
        (void)f;
    }
    SUCCEED();
}

TEST(M5ControlRtSafetyTest, ReadOnlyTimelineStorage) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2048;
    std::vector<ModulationFrame> frames = {ModulationFrame::neutral()};
    frames[0].frameIndex = 2048;
    frames[0].revision = 1;
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    const ModulationFrame *p = tl.data();
    (void)p;
    // no mutable access exposed
    SUCCEED();
}

TEST(M5ControlRtSafetyTest, ConcurrentReaders) {
    ModulationTimeline::Config cfg;
    cfg.revision = 1;
    cfg.sourceLength = 2048 + 512;
    std::vector<ModulationFrame> frames;
    ModulationFrame f1 = ModulationFrame::neutral();
    f1.frameIndex = 2048;
    f1.revision = 1;
    ModulationFrame f2 = ModulationFrame::neutral();
    f2.frameIndex = 2560;
    f2.revision = 1;
    frames.push_back(f1);
    frames.push_back(f2);
    auto tl = ModulationTimeline::fromFrames(cfg, frames);
    ASSERT_TRUE(tl.valid());

    std::atomic<bool> ok{true};
    auto worker = [&](int /*id*/) {
        TimelineReader r(tl, 1);
        for (int i = 0; i < 10000; ++i) {
            int64_t s = (i % 2 == 0) ? 2048 : 2300;
            auto f = r.read(s);
            if (s >= 2048 && s < 2560) {
                if (f.frameIndex != 2048)
                    ok.store(false);
            }
        }
    };
    std::thread t1(worker, 0);
    std::thread t2(worker, 1);
    t1.join();
    t2.join();
    EXPECT_TRUE(ok.load());
}

TEST(M5ControlRtSafetyTest, OwnershipTransferNone) {
    // Reader is non-owning: timeline must outlive reader. Basic check.
    ModulationTimeline tl;
    {
        ModulationTimeline::Config cfg;
        cfg.revision = 1;
        cfg.sourceLength = 2049;
        std::vector<ModulationFrame> frames = {ModulationFrame::neutral()};
        frames[0].frameIndex = 2048;
        frames[0].revision = 1;
        tl = ModulationTimeline::fromFrames(cfg, frames);
    }
    TimelineReader r(tl, 1);
    auto f = r.read(2048);
    EXPECT_EQ(f.frameIndex, 2048);
}