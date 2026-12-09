#include "dsp/m5/DelayCompensation.h"

#include <cmath>
#include <gtest/gtest.h>
#include <vector>

using namespace dsp::m5;

TEST(DelayCompensationTest, AllZeroLatency) {
    std::vector<std::vector<std::int64_t>> paths = {{0}, {0, 0}};
    auto plan = DelayCompensation::plan(paths);
    ASSERT_TRUE(plan.ok);
    EXPECT_EQ(plan.maxLatency, 0);
    for (auto c : plan.compensation)
        EXPECT_EQ(c, 0);
}

TEST(DelayCompensationTest, SingleDelayedPath) {
    std::vector<std::vector<std::int64_t>> paths = {{100}, {0}};
    auto plan = DelayCompensation::plan(paths);
    ASSERT_TRUE(plan.ok);
    EXPECT_EQ(plan.maxLatency, 100);
    EXPECT_EQ(plan.compensation[0], 0);
    EXPECT_EQ(plan.compensation[1], 100);
}

TEST(DelayCompensationTest, SerialSum) {
    std::vector<std::vector<std::int64_t>> paths = {{10, 20, 30}, {5}};
    auto plan = DelayCompensation::plan(paths);
    ASSERT_TRUE(plan.ok);
    EXPECT_EQ(plan.pathLatency[0], 60);
    EXPECT_EQ(plan.maxLatency, 60);
    EXPECT_EQ(plan.compensation[1], 55);
}

TEST(DelayCompensationTest, MaxPaths) {
    std::vector<std::vector<std::int64_t>> paths(16, std::vector<std::int64_t>{5});
    auto plan = DelayCompensation::plan(paths);
    ASSERT_TRUE(plan.ok);
    EXPECT_EQ(plan.pathCount, 16);
}

TEST(DelayCompensationTest, NegativeLatencyRejected) {
    std::vector<std::vector<std::int64_t>> paths = {{-1}};
    auto plan = DelayCompensation::plan(paths);
    EXPECT_FALSE(plan.ok);
}

TEST(DelayCompensationTest, CapacityExceeded) {
    std::vector<std::vector<std::int64_t>> paths(17, std::vector<std::int64_t>{1});
    auto plan = DelayCompensation::plan(paths);
    EXPECT_FALSE(plan.ok);
}

TEST(DelayCompensationTest, CompensationExceedsCapacity) {
    std::vector<std::vector<std::int64_t>> paths = {{0}, {5000}};
    auto plan = DelayCompensation::plan(paths, 100);
    EXPECT_FALSE(plan.ok);
}

TEST(DelayCompensationTest, OverflowRejected) {
    std::vector<std::vector<std::int64_t>> paths = {{std::numeric_limits<std::int64_t>::max(), 1}};
    auto plan = DelayCompensation::plan(paths);
    EXPECT_FALSE(plan.ok);
}

TEST(DelayCompensationTest, DelayLineZeroTransparent) {
    DelayLine dl;
    ASSERT_TRUE(dl.prepare(0, 64));
    std::vector<float> inL = {1, 2, 3, 4}, inR = {5, 6, 7, 8};
    std::vector<float> outL(4), outR(4);
    dl.process(inL.data(), inR.data(), outL.data(), outR.data(), 4);
    for (int i = 0; i < 4; i++) {
        EXPECT_EQ(outL[i], inL[i]);
        EXPECT_EQ(outR[i], inR[i]);
    }
}

TEST(DelayCompensationTest, DelayLineInteger) {
    DelayLine dl;
    ASSERT_TRUE(dl.prepare(2, 64));
    std::vector<float> inL = {1, 2, 3, 4, 5, 6};
    std::vector<float> inR = inL;
    std::vector<float> outL(6), outR(6);
    dl.process(inL.data(), inR.data(), outL.data(), outR.data(), 6);
    // first 2 outputs should be 0 (initial history), then 1,2,...
    EXPECT_EQ(outL[0], 0.0f);
    EXPECT_EQ(outL[1], 0.0f);
    EXPECT_EQ(outL[2], 1.0f);
    EXPECT_EQ(outL[3], 2.0f);
}

TEST(DelayCompensationTest, DelayLineInPlace) {
    DelayLine dl;
    ASSERT_TRUE(dl.prepare(2, 64));
    std::vector<float> L = {1, 2, 3, 4, 5, 6};
    std::vector<float> R = L;
    dl.process(L.data(), R.data(), L.data(), R.data(), 6);
    EXPECT_EQ(L[2], 1.0f);
    EXPECT_EQ(L[3], 2.0f);
}

TEST(DelayCompensationTest, DelayLineReset) {
    DelayLine dl;
    ASSERT_TRUE(dl.prepare(2, 64));
    std::vector<float> L = {1, 2, 3, 4};
    std::vector<float> R = L;
    std::vector<float> oL(4), oR(4);
    dl.process(L.data(), R.data(), oL.data(), oR.data(), 4);
    dl.reset();
    std::vector<float> L2 = {10, 20, 30, 40};
    std::vector<float> R2 = L2;
    std::vector<float> oL2(4), oR2(4);
    dl.process(L2.data(), R2.data(), oL2.data(), oR2.data(), 4);
    EXPECT_EQ(oL2[0], 0.0f);
    EXPECT_EQ(oL2[2], 10.0f);
}

TEST(DelayCompensationTest, ArbitraryPartition) {
    DelayLine dl;
    ASSERT_TRUE(dl.prepare(3, 64));
    std::vector<float> in(10);
    for (int i = 0; i < 10; i++)
        in[i] = i + 1.0f;
    std::vector<float> out(10, 0);
    // process in partitions
    int pos = 0;
    int parts[3] = {2, 3, 5};
    for (int p = 0; p < 3; p++) {
        dl.process(in.data() + pos, in.data() + pos, out.data() + pos, out.data() + pos, parts[p]);
        pos += parts[p];
    }
    // expected delay 3
    for (int i = 0; i < 10; i++) {
        float exp = (i - 3 >= 0) ? (float)(i - 3 + 1) : 0.0f;
        EXPECT_EQ(out[i], exp);
    }
}
