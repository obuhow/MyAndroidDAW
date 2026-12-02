#include "dsp/Mixer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr float kEpsilon = 1e-5f;
constexpr float kPi = 3.14159265358979323846f;

void assertNear(float expected, float actual, float eps = kEpsilon) {
    EXPECT_NEAR(expected, actual, eps);
}

void assertArrayNear(const float* expected, const float* actual, std::size_t count,
                     float eps = kEpsilon) {
    for (std::size_t i = 0; i < count; ++i) {
        EXPECT_NEAR(expected[i], actual[i], eps) << "at index " << i;
    }
}

}  // namespace

TEST(MixerTest, DefaultConstructorSetsMasterGainToOne) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    dsp::TrackBufferView view{};
    view.data = nullptr;
    view.channels = 1;
    view.numFrames = 1;
    dsp::TrackMixParams params{};
    params.gain = 1.0f;
    params.pan = 0.0f;

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);
    assertArrayNear(std::array<float, 2>{0.0f, 0.0f}.data(), output.data(), 2);
}

TEST(MixerTest, SetMasterGainClampsNegativeToOne) {
    dsp::Mixer mixer;
    mixer.setMasterGain(-1.0f);
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);
    assertNear(0.70710678f, output[0]);
    assertNear(0.70710678f, output[1]);
}

TEST(MixerTest, SetMasterGainHandlesNaNAndInf) {
    dsp::Mixer mixer;
    mixer.setMasterGain(std::numeric_limits<float>::quiet_NaN());
    mixer.setMasterGain(std::numeric_limits<float>::infinity());
    mixer.setMasterGain(-std::numeric_limits<float>::infinity());
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);
    assertNear(0.70710678f, output[0]);
    assertNear(0.70710678f, output[1]);
}

TEST(MixerTest, MixBlockWithNullInputDoesNothing) {
    dsp::Mixer mixer;
    std::array<float, 2> output{1.0f, 1.0f};
    dsp::TrackBufferView view{};
    view.data = nullptr;
    view.channels = 1;
    view.numFrames = 1;
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);
    assertArrayNear(std::array<float, 2>{0.0f, 0.0f}.data(), output.data(), 2);
}

TEST(MixerTest, MixBlockWithZeroFramesDoesNothing) {
    dsp::Mixer mixer;
    std::array<float, 2> output{1.0f, 1.0f};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 0};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 0);
}

TEST(MixerTest, MixBlockWithSizeMismatchDoesNothing) {
    dsp::Mixer mixer;
    std::array<float, 2> output{1.0f, 1.0f};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 2> views = {view, view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);
    assertArrayNear(std::array<float, 2>{0.0f, 0.0f}.data(), output.data(), 2);

    std::vector<dsp::TrackBufferView> manyViews(dsp::kMaxTracks + 1, view);
    std::vector<dsp::TrackMixParams> manyParams(dsp::kMaxTracks + 1, params);
    mixer.mixBlock(manyViews, manyParams, output.data(), 1);
    assertArrayNear(std::array<float, 2>{0.0f, 0.0f}.data(), output.data(), 2);
}

TEST(MixerTest, MixBlockWithNullOutputDoesNotCrash) {
    dsp::Mixer mixer;
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, nullptr, 1);
}

TEST(MixerTest, MonoTrackUnityGainCenterPan) {
    dsp::Mixer mixer;
    std::array<float, 4> output{};
    std::array<float, 2> input{0.5f, -0.25f};
    dsp::TrackBufferView view{input.data(), 1, 2};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 2);

    const float expectedGain = std::cos(kPi / 4.0f);
    assertNear(input[0] * expectedGain, output[0]);
    assertNear(input[0] * expectedGain, output[1]);
    assertNear(input[1] * expectedGain, output[2]);
    assertNear(input[1] * expectedGain, output[3]);
}

TEST(MixerTest, MonoTrackPanLeft) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, -1.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    assertNear(1.0f, output[0]);
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, MonoTrackPanRight) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 1.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    assertNear(0.0f, output[0]);
    assertNear(1.0f, output[1]);
}

TEST(MixerTest, MonoTrackEqualPowerPanCenter) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    const float expected = std::cos(kPi / 4.0f);
    assertNear(expected, output[0]);
    assertNear(expected, output[1]);

    const float power = output[0] * output[0] + output[1] * output[1];
    assertNear(1.0f, power);
}

TEST(MixerTest, MonoTrackGainScaling) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};

    dsp::TrackMixParams params{0.5f, 0.0f, false, false};
    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);
    const float expectedGain = std::cos(kPi / 4.0f) * 0.5f;
    assertNear(expectedGain, output[0]);
    assertNear(expectedGain, output[1]);

    params.gain = 2.0f;
    output.fill(0.0f);
    mixer.mixBlock(views, paramArray, output.data(), 1);
    assertNear(expectedGain * 2.0f, output[0]);
    assertNear(expectedGain * 2.0f, output[1]);
}

TEST(MixerTest, StereoTrackUnityGainCenterPan) {
    dsp::Mixer mixer;
    std::array<float, 4> output{};
    std::array<float, 4> input{0.5f, 0.25f, -0.25f, -0.5f};
    dsp::TrackBufferView view{input.data(), 2, 2};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 2);

    const float expectedGain = std::cos(kPi / 4.0f);
    assertNear(input[0] * expectedGain, output[0]);
    assertNear(input[1] * expectedGain, output[1]);
    assertNear(input[2] * expectedGain, output[2]);
    assertNear(input[3] * expectedGain, output[3]);
}

TEST(MixerTest, StereoTrackPanLeft) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 2> input{1.0f, 0.5f};
    dsp::TrackBufferView view{input.data(), 2, 1};
    dsp::TrackMixParams params{1.0f, -1.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    assertNear(1.0f, output[0]);
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, StereoTrackPanRight) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 2> input{0.5f, 1.0f};
    dsp::TrackBufferView view{input.data(), 2, 1};
    dsp::TrackMixParams params{1.0f, 1.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    assertNear(0.0f, output[0]);
    assertNear(1.0f, output[1]);
}

TEST(MixerTest, MultipleTracksSumming) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    std::array<float, 1> input1{0.5f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{1.0f, 0.0f, false, false};

    std::array<float, 1> input2{0.25f};
    dsp::TrackBufferView view2{input2.data(), 1, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, false};

    const float expectedGain = std::cos(kPi / 4.0f);
    const std::array<dsp::TrackBufferView, 2> views = {view1, view2};
    const std::array<dsp::TrackMixParams, 2> paramArray = {params1, params2};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    const float expected = (0.5f + 0.25f) * expectedGain;
    assertNear(expected, output[0]);
    assertNear(expected, output[1]);
}

TEST(MixerTest, MasterGainAppliedAfterMixing) {
    dsp::Mixer mixer;
    mixer.setMasterGain(0.5f);

    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    const float expectedGain = std::cos(kPi / 4.0f) * 0.5f;
    assertNear(expectedGain, output[0]);
    assertNear(expectedGain, output[1]);
}

TEST(MixerTest, MuteTrack) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    std::array<float, 1> input1{1.0f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{1.0f, 0.0f, true, false};

    std::array<float, 1> input2{0.5f};
    dsp::TrackBufferView view2{input2.data(), 1, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, false};

    const float expectedGain = std::cos(kPi / 4.0f);
    const std::array<dsp::TrackBufferView, 2> views = {view1, view2};
    const std::array<dsp::TrackMixParams, 2> paramArray = {params1, params2};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    const float expected = 0.5f * expectedGain;
    assertNear(expected, output[0]);
    assertNear(expected, output[1]);
}

TEST(MixerTest, SoloTrack) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    std::array<float, 1> input1{1.0f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{1.0f, 0.0f, false, true};

    std::array<float, 1> input2{0.5f};
    dsp::TrackBufferView view2{input2.data(), 1, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, false};

    const float expectedGain = std::cos(kPi / 4.0f);
    const std::array<dsp::TrackBufferView, 2> views = {view1, view2};
    const std::array<dsp::TrackMixParams, 2> paramArray = {params1, params2};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    const float expected = 1.0f * expectedGain;
    assertNear(expected, output[0]);
    assertNear(expected, output[1]);
}

TEST(MixerTest, SoloOverridesMute) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    std::array<float, 1> input1{1.0f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{1.0f, 0.0f, true, true};

    std::array<float, 1> input2{0.5f};
    dsp::TrackBufferView view2{input2.data(), 1, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, false};

    const float expectedGain = std::cos(kPi / 4.0f);
    const std::array<dsp::TrackBufferView, 2> views = {view1, view2};
    const std::array<dsp::TrackMixParams, 2> paramArray = {params1, params2};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    const float expected = 1.0f * expectedGain;
    assertNear(expected, output[0]);
    assertNear(expected, output[1]);
}

TEST(MixerTest, MultipleSoloTracks) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    std::array<float, 1> input1{1.0f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{1.0f, 0.0f, false, true};

    std::array<float, 1> input2{0.5f};
    dsp::TrackBufferView view2{input2.data(), 1, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, true};

    std::array<float, 1> input3{0.25f};
    dsp::TrackBufferView view3{input3.data(), 1, 1};
    dsp::TrackMixParams params3{1.0f, 0.0f, false, false};

    const float expectedGain = std::cos(kPi / 4.0f);
    const std::array<dsp::TrackBufferView, 3> views = {view1, view2, view3};
    const std::array<dsp::TrackMixParams, 3> paramArray = {params1, params2, params3};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    const float expected = (1.0f + 0.5f) * expectedGain;
    assertNear(expected, output[0]);
    assertNear(expected, output[1]);
}

TEST(MixerTest, NoSoloTracksAllNonMutedPlay) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    std::array<float, 1> input1{1.0f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{1.0f, 0.0f, false, false};

    std::array<float, 1> input2{0.5f};
    dsp::TrackBufferView view2{input2.data(), 1, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, false};

    std::array<float, 1> input3{0.25f};
    dsp::TrackBufferView view3{input3.data(), 1, 1};
    dsp::TrackMixParams params3{1.0f, 0.0f, true, false};

    const float expectedGain = std::cos(kPi / 4.0f);
    const std::array<dsp::TrackBufferView, 3> views = {view1, view2, view3};
    const std::array<dsp::TrackMixParams, 3> paramArray = {params1, params2, params3};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    const float expected = (1.0f + 0.5f) * expectedGain;
    assertNear(expected, output[0]);
    assertNear(expected, output[1]);
}

TEST(MixerTest, SilenceProducesSilence) {
    dsp::Mixer mixer;
    std::array<float, 4> output{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<float, 2> input{0.0f, 0.0f};
    dsp::TrackBufferView view{input.data(), 1, 2};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 2);

    assertArrayNear(std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}.data(), output.data(), 4);
}

TEST(MixerTest, NaNInputSanitizedToZero) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{std::numeric_limits<float>::quiet_NaN()};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    assertNear(0.0f, output[0]);
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, InfInputSanitizedToZero) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{std::numeric_limits<float>::infinity()};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    assertNear(0.0f, output[0]);
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, NegativeInfInputSanitizedToZero) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{-std::numeric_limits<float>::infinity()};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    assertNear(0.0f, output[0]);
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, GainNaNClampedToZero) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{std::numeric_limits<float>::quiet_NaN(), 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    assertNear(0.0f, output[0]);
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, PanOutOfRangeClamped) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};

    dsp::TrackMixParams params{1.0f, 2.0f, false, false};
    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    mixer.mixBlock(views, paramArray, output.data(), 1);
    assertNear(0.0f, output[0]);
    assertNear(1.0f * std::sin(kPi / 2.0f), output[1]);

    output.fill(0.0f);
    params.pan = -2.0f;
    mixer.mixBlock(views, paramArray, output.data(), 1);
    assertNear(1.0f, output[0]);
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, MixBlockIsNoexcept) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    const std::array<dsp::TrackBufferView, 1> views = {view};
    const std::array<dsp::TrackMixParams, 1> paramArray = {params};
    EXPECT_TRUE(noexcept(mixer.mixBlock(views, paramArray, output.data(), 1)));
}

TEST(MixerTest, dbToLinearHelper) {
    assertNear(1.0f, dsp::dbToLinear(0.0f));
    assertNear(0.5f, dsp::dbToLinear(-6.0206f), 1e-3f);
    assertNear(0.0f, dsp::dbToLinear(-96.0f));
    assertNear(0.0f, dsp::dbToLinear(-100.0f));
    assertNear(2.0f, dsp::dbToLinear(6.0206f), 1e-3f);
}

TEST(MixerTest, ComplexMixWithPanAndGain) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    std::array<float, 1> input1{1.0f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{0.5f, -1.0f, false, false};

    std::array<float, 2> input2{0.5f, 0.5f};
    dsp::TrackBufferView view2{input2.data(), 2, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, false};

    std::array<float, 1> input3{0.25f};
    dsp::TrackBufferView view3{input3.data(), 1, 1};
    dsp::TrackMixParams params3{2.0f, 1.0f, false, false};

    const std::array<dsp::TrackBufferView, 3> views = {view1, view2, view3};
    const std::array<dsp::TrackMixParams, 3> paramArray = {params1, params2, params3};
    mixer.mixBlock(views, paramArray, output.data(), 1);

    const float centerGain = std::cos(kPi / 4.0f);
    assertNear(0.5f + 0.5f * centerGain, output[0]);
    assertNear(0.5f * centerGain + 0.5f, output[1]);
}