#include "dsp/InputRouter.h"

#include <array>

#include <gtest/gtest.h>

namespace {

constexpr std::array<float, 6> kStereoInput{
    0.2F, 0.6F, -0.4F, 0.2F, 0.8F, -0.2F,
};

TEST(InputRouterTest, MonoIn1SelectsAndDuplicatesTheLeftChannel) {
    std::array<float, 3> left{};
    std::array<float, 3> right{};

    dsp::InputRouter::routeInterleavedStereo(kStereoInput.data(), 3, dsp::InputSource::MonoIn1,
                                             left.data(), right.data());

    EXPECT_FLOAT_EQ(left[0], 0.2F);
    EXPECT_FLOAT_EQ(left[1], -0.4F);
    EXPECT_FLOAT_EQ(left[2], 0.8F);
    EXPECT_EQ(left, right);

    std::array<float, 3> mono{};
    dsp::InputRouter::routeInterleavedStereo(kStereoInput.data(), 3, dsp::InputSource::MonoIn1,
                                             mono.data(), nullptr);
    EXPECT_FLOAT_EQ(mono[0], 0.2F);
    EXPECT_FLOAT_EQ(mono[1], -0.4F);
    EXPECT_FLOAT_EQ(mono[2], 0.8F);
}

TEST(InputRouterTest, MonoIn2SelectsAndDuplicatesTheRightChannel) {
    std::array<float, 3> left{};
    std::array<float, 3> right{};

    dsp::InputRouter::routeInterleavedStereo(kStereoInput.data(), 3, dsp::InputSource::MonoIn2,
                                             left.data(), right.data());

    EXPECT_FLOAT_EQ(left[0], 0.6F);
    EXPECT_FLOAT_EQ(left[1], 0.2F);
    EXPECT_FLOAT_EQ(left[2], -0.2F);
    EXPECT_EQ(left, right);
}

TEST(InputRouterTest, StereoIn12DeinterleavesAndCanDownmixToMono) {
    std::array<float, 3> left{};
    std::array<float, 3> right{};

    dsp::InputRouter::routeInterleavedStereo(kStereoInput.data(), 3, dsp::InputSource::StereoIn12,
                                             left.data(), right.data());

    EXPECT_FLOAT_EQ(left[0], 0.2F);
    EXPECT_FLOAT_EQ(left[1], -0.4F);
    EXPECT_FLOAT_EQ(left[2], 0.8F);
    EXPECT_FLOAT_EQ(right[0], 0.6F);
    EXPECT_FLOAT_EQ(right[1], 0.2F);
    EXPECT_FLOAT_EQ(right[2], -0.2F);

    std::array<float, 3> mono{};
    dsp::InputRouter::routeInterleavedStereo(kStereoInput.data(), 3, dsp::InputSource::StereoIn12,
                                             mono.data(), nullptr);
    EXPECT_FLOAT_EQ(mono[0], 0.4F);
    EXPECT_FLOAT_EQ(mono[1], -0.1F);
    EXPECT_FLOAT_EQ(mono[2], 0.3F);
}

TEST(InputRouterTest, RouteToInterleavedSupportsMonoAndStereoDestinations) {
    std::array<float, 3> mono{};
    dsp::InputRouter::routeToInterleaved(kStereoInput.data(), 3, dsp::InputSource::MonoIn2,
                                         mono.data(), 1);
    EXPECT_FLOAT_EQ(mono[0], 0.6F);
    EXPECT_FLOAT_EQ(mono[1], 0.2F);
    EXPECT_FLOAT_EQ(mono[2], -0.2F);

    std::array<float, 6> stereo{};
    dsp::InputRouter::routeToInterleaved(kStereoInput.data(), 3, dsp::InputSource::StereoIn12,
                                         stereo.data(), 2);
    EXPECT_EQ(stereo, kStereoInput);

    dsp::InputRouter::routeToInterleaved(kStereoInput.data(), 3, dsp::InputSource::MonoIn1,
                                         stereo.data(), 2);
    EXPECT_FLOAT_EQ(stereo[0], 0.2F);
    EXPECT_FLOAT_EQ(stereo[1], 0.2F);
    EXPECT_FLOAT_EQ(stereo[2], -0.4F);
    EXPECT_FLOAT_EQ(stereo[3], -0.4F);
    EXPECT_FLOAT_EQ(stereo[4], 0.8F);
    EXPECT_FLOAT_EQ(stereo[5], 0.8F);
}

TEST(InputRouterTest, UnsupportedChannelCountLeavesDestinationUntouched) {
    std::array<float, 6> output{};
    output.fill(9.0F);

    dsp::InputRouter::routeToInterleaved(kStereoInput.data(), 3, dsp::InputSource::StereoIn12,
                                         output.data(), 3);

    EXPECT_EQ(output, (std::array<float, 6>{9.0F, 9.0F, 9.0F, 9.0F, 9.0F, 9.0F}));
}

} // namespace
