#include "dsp/m5/DelayCompensation.h"
#include "dsp/m5/PitchShiftKernel.h"
#include "dsp/m5/VoiceMasterMicroTuner.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <gtest/gtest.h>
#include <vector>

namespace {
using namespace dsp::m5;

TEST(M5MicroTunerRenderContractTest, CancelBeforeRenderDoesNotWrite) {
    VoiceMasterMicroTuner tuner;
    const std::array input{1.0f, 0.0f, -1.0f};
    std::array outLeft{2.0f, 2.0f, 2.0f}, outRight = outLeft;
    const auto untouched = outLeft;
    const std::atomic_bool stop{true};
    EXPECT_EQ(tuner.render({input, input, outLeft, outRight}, {}, 0, 0, {&stop}),
              PitchRenderStatus::Cancelled);
    EXPECT_EQ(outLeft, untouched);
    EXPECT_EQ(outRight, untouched);
}

TEST(M5MicroTunerRenderContractTest, CancelDuringRenderIsDeterministic) {
    constexpr std::size_t count = 32000;
    const std::vector<float> source(count, 0.25f);
    std::vector<float> left(count), right(count);
    std::vector<float> reference;
    for (int repeat = 0; repeat < 2; ++repeat) {
        std::fill(left.begin(), left.end(), -2.f);
        std::fill(right.begin(), right.end(), -2.f);
        std::atomic_bool stop{false};
        const auto command = [](void *context, std::int64_t sample) noexcept {
            if (sample == 12000)
                static_cast<std::atomic_bool *>(context)->store(true, std::memory_order_relaxed);
            return 25.0;
        };
        ASSERT_EQ(
            PitchShiftKernel::render({source, source, left, right}, {&stop, command}, {&stop}),
            PitchRenderStatus::Cancelled);
        EXPECT_NE(left.front(), -2.f);
        EXPECT_EQ(left.back(), -2.f);
        EXPECT_EQ(left, right);
        if (repeat == 0)
            reference = left;
        else
            EXPECT_EQ(left, reference);
    }
}

TEST(M5MicroTunerRenderContractTest, EmptyAndOneSampleRenders) {
    const PitchShiftKernel::Trajectory trajectory{
        nullptr, [](void *, std::int64_t) noexcept { return 25.0; }};
    ASSERT_EQ(PitchShiftKernel::render({}, trajectory), PitchRenderStatus::Complete);
    const std::array impulse{1.0f};
    std::array<float, 1> left{}, right{};
    ASSERT_EQ(PitchShiftKernel::render({impulse, impulse, left, right}, trajectory),
              PitchRenderStatus::Complete);
    EXPECT_EQ(left, right);
    EXPECT_GT(left[0], 0.8f);
}

TEST(M5MicroTunerRtSafetyTest, DelayLineResetClearsPreparedStorage) {
    DelayLine delay;
    ASSERT_TRUE(delay.prepare(2, 4));
    static_assert(noexcept(delay.process(nullptr, nullptr, nullptr, nullptr, 0)));
    const std::array values{1.f, 2.f, 3.f, 4.f};
    std::array<float, 4> left{}, right{};
    delay.process(values.data(), values.data(), left.data(), right.data(), values.size());
    delay.reset();
    const std::array<float, 4> silence{};
    delay.process(silence.data(), silence.data(), left.data(), right.data(), silence.size());
    EXPECT_EQ(left, silence);
    EXPECT_EQ(right, silence);
}
} // namespace
