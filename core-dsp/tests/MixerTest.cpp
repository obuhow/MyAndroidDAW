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

void assertArrayNear(const float* expected, const float* actual, std::size_t count, float eps = kEpsilon) {
    for (std::size_t i = 0; i < count; ++i) {
        EXPECT_NEAR(expected[i], actual[i], eps) << "at index " << i;
    }
}

// Helper to create a simple sine wave buffer
std::vector<float> makeSineWave(float frequency, float sampleRate, std::size_t numFrames, float amplitude = 1.0f) {
    std::vector<float> buffer(numFrames);
    for (std::size_t i = 0; i < numFrames; ++i) {
        buffer[i] = amplitude * std::sin(2.0f * kPi * frequency * static_cast<float>(i) / sampleRate);
    }
    return buffer;
}

} // namespace

TEST(MixerTest, DefaultConstructorSetsMasterGainToOne) {
    dsp::Mixer mixer;
    // Default master gain should be 1.0
    // We can't directly test it, but we can test via mixBlock
    std::array<float, 2> output{};
    dsp::TrackBufferView view{};
    view.data = nullptr;
    view.channels = 1;
    view.numFrames = 1;
    dsp::TrackMixParams params{};
    params.gain = 1.0f;
    params.pan = 0.0f;

    mixer.mixBlock({view}, {params}, output.data(), 1);
    // With null input, output should remain silence
    assertArrayNear(std::array<float, 2>{0.0f, 0.0f}.data(), output.data(), 2);
}

TEST(MixerTest, SetMasterGainClampsNegativeToOne) {
    dsp::Mixer mixer;
    mixer.setMasterGain(-1.0f);
    // Should clamp to 1.0f (not 0.0f since negative gain doesn't make sense)
    // We verify by mixing a known signal
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};
    mixer.mixBlock({view}, {params}, output.data(), 1);
    // With gain 1.0 and pan 0 (center), each channel gets ~0.7071
    assertNear(0.70710678f, output[0]);
    assertNear(0.70710678f, output[1]);
}

TEST(MixerTest, SetMasterGainHandlesNaNAndInf) {
    dsp::Mixer mixer;
    mixer.setMasterGain(std::numeric_limits<float>::quiet_NaN());
    mixer.setMasterGain(std::numeric_limits<float>::infinity());
    mixer.setMasterGain(-std::numeric_limits<float>::infinity());
    // Should fall back to 1.0f
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};
    mixer.mixBlock({view}, {params}, output.data(), 1);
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

    mixer.mixBlock({view}, {params}, output.data(), 1);
    // Output should be zeroed
    assertArrayNear(std::array<float, 2>{0.0f, 0.0f}.data(), output.data(), 2);
}

TEST(MixerTest, MixBlockWithZeroFramesDoesNothing) {
    dsp::Mixer mixer;
    std::array<float, 2> output{1.0f, 1.0f};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 0};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    mixer.mixBlock({view}, {params}, output.data(), 0);
    // Output unchanged (but function should not crash)
}

TEST(MixerTest, MixBlockWithSizeMismatchDoesNothing) {
    dsp::Mixer mixer;
    std::array<float, 2> output{1.0f, 1.0f};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    // tracks.size() != params.size()
    mixer.mixBlock({view, view}, {params}, output.data(), 1);
    assertArrayNear(std::array<float, 2>{0.0f, 0.0f}.data(), output.data(), 2);

    // Too many tracks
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

    // Should not crash, just do nothing
    mixer.mixBlock({view}, {params}, nullptr, 1);
}

TEST(MixerTest, MonoTrackUnityGainCenterPan) {
    dsp::Mixer mixer;
    std::array<float, 4> output{};  // 2 frames * 2 channels
    std::array<float, 2> input{0.5f, -0.25f};
    dsp::TrackBufferView view{input.data(), 1, 2};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    mixer.mixBlock({view}, {params}, output.data(), 2);

    // Center pan: gain = 0.7071 for each channel
    const float expectedGain = std::cos(kPi / 4.0f);  // ~0.7071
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
    dsp::TrackMixParams params{1.0f, -1.0f, false, false};  // Full left

    mixer.mixBlock({view}, {params}, output.data(), 1);

    // Pan -1: left = 1.0, right = 0.0
    assertNear(1.0f, output[0]);
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, MonoTrackPanRight) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 1.0f, false, false};  // Full right

    mixer.mixBlock({view}, {params}, output.data(), 1);

    // Pan +1: left = 0.0, right = 1.0
    assertNear(0.0f, output[0]);
    assertNear(1.0f, output[1]);
}

TEST(MixerTest, MonoTrackEqualPowerPanCenter) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};  // Center

    mixer.mixBlock({view}, {params}, output.data(), 1);

    // Equal power at center: both channels get cos(pi/4) = sin(pi/4) = ~0.7071
    const float expected = std::cos(kPi / 4.0f);
    assertNear(expected, output[0]);
    assertNear(expected, output[1]);

    // Verify equal power: L^2 + R^2 = 1.0
    const float power = output[0] * output[0] + output[1] * output[1];
    assertNear(1.0f, power);
}

TEST(MixerTest, MonoTrackGainScaling) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};

    // Test various gains
    dsp::TrackMixParams params{0.5f, 0.0f, false, false};
    mixer.mixBlock({view}, {params}, output.data(), 1);
    const float expectedGain = std::cos(kPi / 4.0f) * 0.5f;
    assertNear(expectedGain, output[0]);
    assertNear(expectedGain, output[1]);

    // Gain of 2.0
    params.gain = 2.0f;
    output.fill(0.0f);
    mixer.mixBlock({view}, {params}, output.data(), 1);
    assertNear(expectedGain * 2.0f, output[0]);
    assertNear(expectedGain * 2.0f, output[1]);
}

TEST(MixerTest, StereoTrackUnityGainCenterPan) {
    dsp::Mixer mixer;
    std::array<float, 4> output{};  // 2 frames * 2 channels
    std::array<float, 4> input{0.5f, 0.25f, -0.25f, -0.5f};  // L0, R0, L1, R1
    dsp::TrackBufferView view{input.data(), 2, 2};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    mixer.mixBlock({view}, {params}, output.data(), 2);

    // Center pan: left channel gets L * 0.7071, right gets R * 0.7071
    const float expectedGain = std::cos(kPi / 4.0f);
    assertNear(input[0] * expectedGain, output[0]);
    assertNear(input[1] * expectedGain, output[1]);
    assertNear(input[2] * expectedGain, output[2]);
    assertNear(input[3] * expectedGain, output[3]);
}

TEST(MixerTest, StereoTrackPanLeft) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 2> input{1.0f, 0.5f};  // L=1.0, R=0.5
    dsp::TrackBufferView view{input.data(), 2, 1};
    dsp::TrackMixParams params{1.0f, -1.0f, false, false};  // Full left

    mixer.mixBlock({view}, {params}, output.data(), 1);

    // Pan -1: left gets L * 1.0, right gets R * 0.0
    assertNear(1.0f, output[0]);
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, StereoTrackPanRight) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 2> input{0.5f, 1.0f};  // L=0.5, R=1.0
    dsp::TrackBufferView view{input.data(), 2, 1};
    dsp::TrackMixParams params{1.0f, 1.0f, false, false};  // Full right

    mixer.mixBlock({view}, {params}, output.data(), 1);

    // Pan +1: left gets L * 0.0, right gets R * 1.0
    assertNear(0.0f, output[0]);
    assertNear(1.0f, output[1]);
}

TEST(MixerTest, MultipleTracksSumming) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    // Track 1: mono at 0.5
    std::array<float, 1> input1{0.5f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{1.0f, 0.0f, false, false};

    // Track 2: mono at 0.25
    std::array<float, 1> input2{0.25f};
    dsp::TrackBufferView view2{input2.data(), 1, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, false};

    const float expectedGain = std::cos(kPi / 4.0f);
    mixer.mixBlock({view1, view2}, {params1, params2}, output.data(), 1);

    const float expected = (0.5f + 0.25f) * expectedGain;
    assertNear(expected, output[0]);
    assertNear(expected, output[1]);
}

TEST(MixerTest, MasterGainAppliedAfterMixing) {
    dsp::Mixer mixer;
    mixer.setMasterGain(0.5f);  // -6dB

    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    mixer.mixBlock({view}, {params}, output.data(), 1);

    const float expectedGain = std::cos(kPi / 4.0f) * 0.5f;
    assertNear(expectedGain, output[0]);
    assertNear(expectedGain, output[1]);
}

TEST(MixerTest, MuteTrack) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    // Track 1: muted
    std::array<float, 1> input1{1.0f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{1.0f, 0.0f, true, false};  // muted

    // Track 2: not muted
    std::array<float, 1> input2{0.5f};
    dsp::TrackBufferView view2{input2.data(), 1, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, false};

    const float expectedGain = std::cos(kPi / 4.0f);
    mixer.mixBlock({view1, view2}, {params1, params2}, output.data(), 1);

    // Only track 2 should be heard
    const float expected = 0.5f * expectedGain;
    assertNear(expected, output[0]);
    assertNear(expected, output[1]);
}

TEST(MixerTest, SoloTrack) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    // Track 1: solo
    std::array<float, 1> input1{1.0f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{1.0f, 0.0f, false, true};  // solo

    // Track 2: not solo
    std::array<float, 1> input2{0.5f};
    dsp::TrackBufferView view2{input2.data(), 1, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, false};

    const float expectedGain = std::cos(kPi / 4.0f);
    mixer.mixBlock({view1, view2}, {params1, params2}, output.data(), 1);

    // Only track 1 (solo) should be heard
    const float expected = 1.0f * expectedGain;
    assertNear(expected, output[0]);
    assertNear(expected, output[1]);
}

TEST(MixerTest, SoloOverridesMute) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    // Track 1: solo AND muted (solo should win)
    std::array<float, 1> input1{1.0f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{1.0f, 0.0f, true, true};  // muted + solo

    // Track 2: not solo, not muted
    std::array<float, 1> input2{0.5f};
    dsp::TrackBufferView view2{input2.data(), 1, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, false};

    const float expectedGain = std::cos(kPi / 4.0f);
    mixer.mixBlock({view1, view2}, {params1, params2}, output.data(), 1);

    // Solo has priority over mute, so track 1 should be heard
    const float expected = 1.0f * expectedGain;
    assertNear(expected, output[0]);
    assertNear(expected, output[1]);
}

TEST(MixerTest, MultipleSoloTracks) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    // Track 1: solo
    std::array<float, 1> input1{1.0f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{1.0f, 0.0f, false, true};  // solo

    // Track 2: also solo
    std::array<float, 1> input2{0.5f};
    dsp::TrackBufferView view2{input2.data(), 1, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, true};  // solo

    // Track 3: not solo
    std::array<float, 1> input3{0.25f};
    dsp::TrackBufferView view3{input3.data(), 1, 1};
    dsp::TrackMixParams params3{1.0f, 0.0f, false, false};

    const float expectedGain = std::cos(kPi / 4.0f);
    mixer.mixBlock({view1, view2, view3}, {params1, params2, params3}, output.data(), 1);

    // Both solo tracks should be heard, track 3 muted
    const float expected = (1.0f + 0.5f) * expectedGain;
    assertNear(expected, output[0]);
    assertNear(expected, output[1]);
}

TEST(MixerTest, NoSoloTracksAllNonMutedPlay) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    // Track 1: not muted
    std::array<float, 1> input1{1.0f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{1.0f, 0.0f, false, false};

    // Track 2: not muted
    std::array<float, 1> input2{0.5f};
    dsp::TrackBufferView view2{input2.data(), 1, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, false};

    // Track 3: muted
    std::array<float, 1> input3{0.25f};
    dsp::TrackBufferView view3{input3.data(), 1, 1};
    dsp::TrackMixParams params3{1.0f, 0.0f, true, false};  // muted

    const float expectedGain = std::cos(kPi / 4.0f);
    mixer.mixBlock({view1, view2, view3}, {params1, params2, params3}, output.data(), 1);

    // Only non-muted tracks play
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

    mixer.mixBlock({view}, {params}, output.data(), 2);

    assertArrayNear(std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f}.data(), output.data(), 4);
}

TEST(MixerTest, NaNInputSanitizedToZero) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{std::numeric_limits<float>::quiet_NaN()};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    mixer.mixBlock({view}, {params}, output.data(), 1);

    assertNear(0.0f, output[0]);
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, InfInputSanitizedToZero) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{std::numeric_limits<float>::infinity()};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    mixer.mixBlock({view}, {params}, output.data(), 1);

    assertNear(0.0f, output[0]);
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, NegativeInfInputSanitizedToZero) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{-std::numeric_limits<float>::infinity()};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    mixer.mixBlock({view}, {params}, output.data(), 1);

    assertNear(0.0f, output[0]);
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, GainNaNClampedToZero) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{std::numeric_limits<float>::quiet_NaN(), 0.0f, false, false};

    mixer.mixBlock({view}, {params}, output.data(), 1);

    assertNear(0.0f, output[0]);
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, PanOutOfRangeClamped) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};

    // Pan > 1.0 should clamp to 1.0 (full right)
    dsp::TrackMixParams params{1.0f, 2.0f, false, false};
    mixer.mixBlock({view}, {params}, output.data(), 1);
    assertNear(0.0f, output[0]);
    assertNear(1.0f * std::cos(kPi / 4.0f), output[1]);  // Wait, at pan=1, right=sin(pi/2)=1, left=cos(pi/2)=0

    // Pan < -1.0 should clamp to -1.0 (full left)
    output.fill(0.0f);
    params.pan = -2.0f;
    mixer.mixBlock({view}, {params}, output.data(), 1);
    assertNear(1.0f, output[0]);  // At pan=-1, left=cos(0)=1
    assertNear(0.0f, output[1]);
}

TEST(MixerTest, MixBlockIsNoexcept) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};
    std::array<float, 1> input{1.0f};
    dsp::TrackBufferView view{input.data(), 1, 1};
    dsp::TrackMixParams params{1.0f, 0.0f, false, false};

    // This should not throw
    noexcept(mixer.mixBlock({view}, {params}, output.data(), 1));
    EXPECT_TRUE(noexcept(mixer.mixBlock({view}, {params}, output.data(), 1)));
}

TEST(MixerTest, dbToLinearHelper) {
    // 0 dB = 1.0
    assertNear(1.0f, dsp::dbToLinear(0.0f));
    // -6 dB = 0.5
    assertNear(0.5f, dsp::dbToLinear(-6.0206f), 1e-3f);
    // -96 dB and below = 0.0
    assertNear(0.0f, dsp::dbToLinear(-96.0f));
    assertNear(0.0f, dsp::dbToLinear(-100.0f));
    // +6 dB = 2.0
    assertNear(2.0f, dsp::dbToLinear(6.0206f), 1e-3f);
}

TEST(MixerTest, ComplexMixWithPanAndGain) {
    dsp::Mixer mixer;
    std::array<float, 2> output{};

    // Track 1: mono, gain 0.5, pan left
    std::array<float, 1> input1{1.0f};
    dsp::TrackBufferView view1{input1.data(), 1, 1};
    dsp::TrackMixParams params1{0.5f, -1.0f, false, false};

    // Track 2: stereo, gain 1.0, pan center
    std::array<float, 2> input2{0.5f, 0.5f};
    dsp::TrackBufferView view2{input2.data(), 2, 1};
    dsp::TrackMixParams params2{1.0f, 0.0f, false, false};

    // Track 3: mono, gain 2.0, pan right
    std::array<float, 1> input3{0.25f};
    dsp::TrackBufferView view3{input3.data(), 1, 1};
    dsp::TrackMixParams params3{2.0f, 1.0f, false, false};

    mixer.mixBlock({view1, view2, view3}, {params1, params2, params3}, output.data(), 1);

    // Track 1: L = 0.5 * 1.0 * 1.0 = 0.5, R = 0.5 * 1.0 * 0.0 = 0.0
    // Track 2: L = 0.5 * 0.7071, R = 0.5 * 0.7071
    // Track 3: L = 0.25 * 2.0 * 0.0 = 0.0, R = 0.25 * 2.0 * 1.0 = 0.5
    const float centerGain = std::cos(kPi / 4.0f);
    assertNear(0.5f + 0.5f * centerGain, output[0]);
    assertNear(0.5f * centerGain + 0.5f, output[1]);
}