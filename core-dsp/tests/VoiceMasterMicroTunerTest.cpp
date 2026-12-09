#include "dsp/m5/VoiceMasterMicroTuner.h"

#include "PitchShiftMeasurement.h"
#include "dsp/m5/MicroTunerControl.h"

#include <array>
#include <bit>
#include <cstring>
#include <gtest/gtest.h>
#include <limits>

namespace {
using namespace dsp::m5;
namespace measure = pitch_measurement;
constexpr int kFs = 48000;
constexpr int kFrames = 7 * kFs;
constexpr int kSettled = 5 * kFs;

struct Stereo {
    std::vector<float> left, right;
    explicit Stereo(std::size_t count) : left(count), right(count) {}
    PitchRenderBuffers buffers(Stereo &out) const { return {left, right, out.left, out.right}; }
};

std::span<const float> settled(const std::vector<float> &pcm) {
    return std::span(pcm).subspan(kFs, kSettled);
}

void generate(Stereo &pcm, double frequency, double rightGain = 1, double rightPhase = 0,
              double rightFrequency = 0) {
    if (rightFrequency == 0)
        rightFrequency = frequency;
    for (std::size_t i = 0; i < pcm.left.size(); ++i) {
        pcm.left[i] = static_cast<float>(0.25 * std::sin(measure::kTurn * frequency * i / kFs));
        pcm.right[i] = static_cast<float>(
            rightGain * 0.25 * std::sin(measure::kTurn * rightFrequency * i / kFs + rightPhase));
    }
}

ModulationTimeline makeTimeline(std::int64_t length, double cents, bool step = false) {
    ModulationTimeline::Config cfg;
    cfg.revision = 7;
    cfg.sourceLength = length;
    std::vector<ModulationFrame> frames;
    for (std::int64_t index = cfg.windowSize; index <= length; index += cfg.hopSize) {
        auto frame = ModulationFrame::neutral();
        frame.revision = cfg.revision;
        frame.frameIndex = index;
        frame.freqHz =
            static_cast<float>(440 * std::exp2((step && index >= 24000 ? -cents : cents) / 1200.0));
        frame.midiNote = 69;
        frame.voiced = true;
        frame.pitchConfidence = 0.95f;
        frame.validFlags = ModulationFrame::ValidPitch;
        frames.push_back(frame);
    }
    return ModulationTimeline::fromFrames(cfg, std::move(frames));
}

PitchRenderStatus shift(const Stereo &in, Stereo &out, double cents) {
    const PitchShiftKernel::Trajectory trajectory{
        &cents, [](void *value, std::int64_t) noexcept { return *static_cast<double *>(value); }};
    return PitchShiftKernel::render(in.buffers(out),
                                    cents == 0 ? PitchShiftKernel::Trajectory{} : trajectory);
}

bool identical(const std::vector<float> &a, const std::vector<float> &b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

bool finite(const std::vector<float> &values) {
    return std::all_of(values.begin(), values.end(),
                       [](float value) { return std::isfinite(value); });
}
} // namespace

TEST(VoiceMasterMicroTunerTest, ExactBypassFollowZero) {
    MicroTunerConfig cfg;
    cfg.followAmount01 = 0;
    VoiceMasterMicroTuner tuner(cfg);
    Stereo input(4096), out(4096);
    generate(input, 440);
    input.left[3] = -0.0f;
    input.right[7] = std::bit_cast<float>(0x7fc01234u);
    const auto timeline = makeTimeline(4096, 25);
    ASSERT_TRUE(timeline.valid());
    ASSERT_EQ(tuner.render(input.buffers(out), timeline, 7), PitchRenderStatus::Complete);
    EXPECT_TRUE(identical(input.left, out.left));
    EXPECT_TRUE(identical(input.right, out.right));
    EXPECT_EQ(tuner.latencySamples(), 0);
}

TEST(VoiceMasterMicroTunerTest, ZeroShiftExactDelay) {
    // Offline alignment: the exact integer displacement is zero.
    VoiceMasterMicroTuner tuner;
    Stereo input(8192), out(8192);
    input.left[1] = 1;
    input.right.back() = -1;
    ASSERT_EQ(tuner.render(input.buffers(out), makeTimeline(8192, 0), 7),
              PitchRenderStatus::Complete);
    EXPECT_TRUE(identical(input.left, out.left));
    EXPECT_TRUE(identical(input.right, out.right));
    EXPECT_EQ(tuner.latencySamples(), 0);
}

TEST(VoiceMasterMicroTunerTest, PitchAccuracy) {
    Stereo in(kFrames), out(kFrames);
    for (double frequency : {55.0, 82.4069, 110.0, 220.0, 440.0, 880.0, 1760.0}) {
        generate(in, frequency);
        for (double cents : {-50., -25., -10., 0., 10., 25., 50.}) {
            if (frequency < 110 && std::abs(cents) < 25)
                continue;
            SCOPED_TRACE(::testing::Message() << frequency << " Hz, " << cents << " cents");
            ASSERT_EQ(shift(in, out, cents), PitchRenderStatus::Complete);
            EXPECT_TRUE(finite(out.left));
            EXPECT_TRUE(finite(out.right));
            const auto samples = settled(out.left);
            const auto dominant = measure::Spectrum(samples).dominant(20);
            const auto fitted = measure::refine(samples, dominant.hz);
            const auto expected = frequency * std::exp2(cents / 1200);
            EXPECT_LE(std::abs(measure::cents(fitted.hz, expected)), 0.5);
            EXPECT_LE(std::abs(measure::db(measure::rms(samples) / measure::rms(settled(in.left)))),
                      1.0);
        }
    }
}

TEST(VoiceMasterMicroTunerTest, RMSStability) {
    VoiceMasterMicroTuner tuner;
    Stereo in(kFrames), out(kFrames);
    generate(in, 440);
    ASSERT_EQ(tuner.render(in.buffers(out), makeTimeline(kFrames, 25), 7),
              PitchRenderStatus::Complete);
    EXPECT_NEAR(tuner.currentShiftCents(), 25, 0.001);
    EXPECT_LE(
        std::abs(measure::db(measure::rms(settled(out.left)) / measure::rms(settled(in.left)))),
        1.0);
    const auto samples = settled(out.left);
    const auto dominant = measure::Spectrum(samples).dominant(20);
    const auto fitted = measure::refine(samples, dominant.hz);
    EXPECT_LE(std::abs(measure::cents(fitted.hz, 440 * std::exp2(25.0 / 1200))), 0.5);
}

TEST(VoiceMasterMicroTunerTest, StereoIdentical) {
    Stereo in(kFs), out(kFs);
    generate(in, 440);
    ASSERT_EQ(shift(in, out, 15), PitchRenderStatus::Complete);
    EXPECT_TRUE(identical(out.left, out.right));
    EXPECT_NE(out.left, in.left);
}

TEST(VoiceMasterMicroTunerTest, StereoOppositePolarity) {
    Stereo in(kFs), out(kFs);
    generate(in, 440, -1);
    ASSERT_EQ(shift(in, out, 15), PitchRenderStatus::Complete);
    double maxError = 0;
    for (std::size_t i = 0; i < out.left.size(); ++i)
        maxError = std::max(maxError, std::abs(static_cast<double>(out.left[i] + out.right[i])));
    EXPECT_EQ(maxError, 0);
    EXPECT_NE(out.left, in.left);
}

TEST(VoiceMasterMicroTunerTest, RejectsAliasPreservesSource) {
    VoiceMasterMicroTuner tuner;
    Stereo in(8192), out(8192);
    generate(in, 440, 0.6);
    const auto original = in;
    const auto control = makeTimeline(8192, 25);
    EXPECT_EQ(tuner.render(in.buffers(in), control, 7), PitchRenderStatus::InvalidBuffers);
    EXPECT_EQ(tuner.render(in.buffers(out), control, 7, -1), PitchRenderStatus::InvalidRange);
    EXPECT_EQ(tuner.render(in.buffers(out), control, 7), PitchRenderStatus::Complete);
    EXPECT_TRUE(identical(in.left, original.left));
    EXPECT_TRUE(identical(in.right, original.right));
    EXPECT_NE(in.left, out.left);
}

TEST(VoiceMasterMicroTunerTest, ResetClears) {
    VoiceMasterMicroTuner tuner;
    Stereo in(8192), out(8192), repeat(8192);
    generate(in, 220);
    const auto control = makeTimeline(8192, 25);
    ASSERT_EQ(tuner.render(in.buffers(out), control, 7), PitchRenderStatus::Complete);
    EXPECT_GT(tuner.currentShiftCents(), 24);
    tuner.reset();
    EXPECT_EQ(tuner.currentShiftCents(), 0);
    EXPECT_EQ(tuner.estimatedCenterCents(), 0);
    ASSERT_EQ(tuner.render(in.buffers(repeat), control, 7), PitchRenderStatus::Complete);
    EXPECT_TRUE(identical(out.left, repeat.left));
    EXPECT_TRUE(identical(out.right, repeat.right));
    ASSERT_EQ(tuner.render(in.buffers(repeat), control, 8), PitchRenderStatus::Complete);
    EXPECT_TRUE(identical(in.left, repeat.left)); // Wrong revision: neutral.
}

TEST(VoiceMasterMicroTunerTest, BlockPartitionDeterminism) {
    constexpr std::size_t length = 2 * kFs;
    Stereo in(length), expected(length), actual(length);
    generate(in, 440, 0.37, 0.7);
    const auto timeline = makeTimeline(length, 25, true);
    VoiceMasterMicroTuner tuner;
    ASSERT_EQ(tuner.render(in.buffers(expected), timeline, 7), PitchRenderStatus::Complete);
    const TimelineReader reader(timeline);
    const PitchShiftKernel::Trajectory makeTrajectory{
        nullptr, [](void *values, std::int64_t sample) noexcept {
            return (*static_cast<std::vector<double> *>(values))[sample];
        }};
    const std::array<std::size_t, 6> irregular{7, 1024, 511, 1, 71, 4096};
    for (std::size_t block : {1, 64, 128, 256, 511, 512, 1024, 4096, 0}) {
        MicroTunerControl control;
        std::vector<double> values(length);
        std::size_t nextEvent = timeline.windowSize(), partition = 0;
        for (std::size_t begin = 0; begin < length;) {
            const auto count = block == 0 ? irregular[partition++ % irregular.size()] : block;
            const auto end = std::min(length, begin + count);
            while (begin < end) {
                if (begin == nextEvent) {
                    control.update(reader.read(begin), begin);
                    nextEvent += timeline.hopSize();
                }
                const auto boundary = std::min(end, nextEvent);
                control.tickBlock(boundary - begin, values.data() + begin);
                begin = boundary;
            }
        }
        auto trajectory = makeTrajectory;
        trajectory.context = &values;
        ASSERT_EQ(PitchShiftKernel::render(in.buffers(actual), trajectory),
                  PitchRenderStatus::Complete);
        EXPECT_TRUE(identical(expected.left, actual.left)) << block;
        EXPECT_TRUE(identical(expected.right, actual.right)) << block;
    }
}

TEST(VoiceMasterMicroTunerTest, NonfiniteControlFallback) {
    Stereo in(512), neutral(512), out(512);
    generate(in, 220);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    auto read = [](void *, std::int64_t) noexcept { return 0.0; };
    ASSERT_EQ(PitchShiftKernel::render(in.buffers(neutral), {nullptr, read}),
              PitchRenderStatus::Complete);
    ASSERT_EQ(shift(in, out, nan), PitchRenderStatus::Complete);
    EXPECT_TRUE(identical(neutral.left, out.left));
    EXPECT_TRUE(identical(neutral.right, out.right));
}

TEST(VoiceMasterMicroTunerTest, Silence) {
    Stereo in(512), out(512);
    ASSERT_EQ(shift(in, out, 25), PitchRenderStatus::Complete);
    EXPECT_EQ(in.left, out.left);
    EXPECT_EQ(in.right, out.right);
}

TEST(VoiceMasterMicroTunerTest, LongContinuousProcessing) {
    Stereo in(10 * kFs), out(10 * kFs);
    generate(in, 220, 0.7, 0.2, 440);
    std::int64_t samplesRead = 0;
    const auto smooth = [](void *context, std::int64_t sample) noexcept {
        auto &count = *static_cast<std::int64_t *>(context);
        if (count != sample)
            count = -1;
        else
            ++count;
        return 20 * std::sin(measure::kTurn * 0.2 * sample / kFs);
    };
    ASSERT_EQ(PitchShiftKernel::render(in.buffers(out), {&samplesRead, smooth}),
              PitchRenderStatus::Complete);
    EXPECT_EQ(samplesRead, 10 * kFs);
    EXPECT_TRUE(finite(out.left));
    EXPECT_TRUE(finite(out.right));
}

TEST(VoiceMasterMicroTunerTest, PolyphonicComponents) {
    using Partial = std::pair<double, double>;
    const double cSharp = std::exp2(4.0 / 12), c = std::exp2(3.0 / 12), e = std::exp2(7.0 / 12);
    std::vector<std::vector<Partial>> scenes{
        {{220, .13}, {220 * cSharp, .10}, {220 * e, .08}},
        {{220, .13}, {220 * c, .10}, {220 * e, .08}},
        {{55, .12}, {440, .10}, {440 * cSharp, .08}, {440 * e, .07}},
        {{440, .12}, {445, .12}},
        {}};
    for (int harmonic = 1; harmonic <= 12; ++harmonic)
        scenes.back().emplace_back(110.0 * harmonic, .18 / harmonic);
    Stereo in(kFrames), out(kFrames);
    for (const auto &scene : scenes) {
        std::vector<double> frequencies;
        for (const auto &[frequency, amplitude] : scene)
            frequencies.push_back(frequency);
        for (std::size_t i = 0; i < in.left.size(); ++i) {
            double value = 0;
            for (const auto &[frequency, amplitude] : scene)
                value += amplitude * std::sin(measure::kTurn * frequency * i / kFs);
            in.right[i] = in.left[i] = static_cast<float>(value);
        }
        const auto original = measure::fitComponents(settled(in.left), frequencies);
        for (double cents : {-25., 25.}) {
            ASSERT_EQ(shift(in, out, cents), PitchRenderStatus::Complete);
            const double ratio = std::exp2(cents / 1200);
            auto target = frequencies;
            for (auto &f : target)
                f *= ratio;
            const auto samples = settled(out.left);
            const measure::Spectrum spectrum(samples);
            std::vector<double> measured;
            for (std::size_t i = 0; i < target.size(); ++i) {
                const double low = i == 0 ? target[i] * 0.8 : 0.5 * (target[i - 1] + target[i]);
                const double high =
                    i + 1 == target.size() ? target[i] * 1.2 : 0.5 * (target[i] + target[i + 1]);
                measured.push_back(measure::refine(samples, spectrum.dominant(low, high).hz).hz);
            }
            const auto fitted = measure::fitComponents(samples, measured);
            for (std::size_t i = 0; i < target.size(); ++i) {
                SCOPED_TRACE(::testing::Message()
                             << frequencies[i] << " Hz, " << cents << " cents");
                EXPECT_LE(std::abs(measure::cents(measured[i], target[i])), 0.5);
                EXPECT_LE(std::abs(measure::db(fitted[i].amplitude() / original[i].amplitude())),
                          1.0);
            }
        }
    }
}

TEST(VoiceMasterMicroTunerTest, PreservesPeaksAboveFullScale) {
    Stereo in(kFs), out(kFs);
    generate(in, 440);
    for (std::size_t i = 0; i < in.left.size(); ++i) {
        in.left[i] *= 8;
        in.right[i] *= 8;
    }
    ASSERT_EQ(shift(in, out, 25), PitchRenderStatus::Complete);
    EXPECT_GT(*std::max_element(out.left.begin(), out.left.end()), 1.9f);
    EXPECT_LT(*std::min_element(out.left.begin(), out.left.end()), -1.9f);
}
