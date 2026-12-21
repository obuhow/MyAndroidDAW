#include "dsp/m5/VoiceMasterMicroTuner.h"

#include "PitchShiftMeasurement.h"
#include "dsp/m5/M5FeatureExtractor.h"
#include "dsp/m5/MicroTunerControl.h"

#include <array>
#include <atomic>
#include <bit>
#include <cstring>
#include <gtest/gtest.h>
#include <limits>
#include <tuple>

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

struct SessionInput {
    std::span<const float> left, right;
};

bool readSessionInput(void *context, std::int64_t first, std::span<float> left,
                      std::span<float> right) {
    auto &input = *static_cast<SessionInput *>(context);
    if (first < 0 || static_cast<std::uint64_t>(first) + left.size() > input.left.size() ||
        input.right.size() != input.left.size() || left.size() != right.size())
        return false;
    const auto offset = static_cast<std::size_t>(first);
    std::copy_n(input.left.begin() + offset, left.size(), left.begin());
    std::copy_n(input.right.begin() + offset, right.size(), right.begin());
    return true;
}

struct FixedTrajectory {
    double cents;
    static double read(void *context, std::int64_t) noexcept {
        return static_cast<FixedTrajectory *>(context)->cents;
    }
};

// Alternating polarity, a step, and a slow sweep exercise changing commands.
double varyingCents(void *, std::int64_t sample) noexcept {
    if (sample < 9000)
        return 31.0;
    if (sample < 21000)
        return -44.0;
    return 35.0 * std::sin(measure::kTurn * 1.7 * static_cast<double>(sample) / kFs);
}

struct SessionSink {
    Stereo &output;
    std::int64_t next = 0;
    std::int64_t failAt = -1;
    static bool write(void *context, std::int64_t first, std::span<const float> left,
                      std::span<const float> right) {
        auto &sink = *static_cast<SessionSink *>(context);
        if (first != sink.next || first == sink.failAt || left.size() != right.size() ||
            static_cast<std::uint64_t>(first) + left.size() > sink.output.left.size())
            return false;
        std::copy(left.begin(), left.end(), sink.output.left.begin() + first);
        std::copy(right.begin(), right.end(), sink.output.right.begin() + first);
        sink.next += static_cast<std::int64_t>(left.size());
        return true;
    }
};

ModulationTimeline lossTimeline(std::int64_t length, double cents, std::int64_t acquire,
                                std::int64_t loss) {
    ModulationTimeline::Config cfg;
    cfg.revision = 7;
    cfg.sourceLength = length;
    std::vector<ModulationFrame> frames;
    for (std::int64_t index = cfg.windowSize; index <= length; index += cfg.hopSize) {
        auto frame = ModulationFrame::neutral();
        frame.revision = cfg.revision;
        frame.frameIndex = index;
        if (index >= acquire && index < loss) {
            frame.freqHz = static_cast<float>(440 * std::exp2(cents / 1200.0));
            frame.midiNote = 69;
            frame.voiced = true;
            frame.pitchConfidence = 0.95f;
            frame.validFlags = ModulationFrame::ValidPitch;
        }
        frames.push_back(frame);
    }
    return ModulationTimeline::fromFrames(cfg, std::move(frames));
}
} // namespace

TEST(VoiceMasterMicroTunerTest, ExactBypassFollowZero) {
    MicroTunerConfig cfg;
    cfg.followAmount01 = 0;
    cfg.applyAuthoredCommand = true;
    cfg.justIntonation = true;
    cfg.fusionFrictionCents = 12;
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

TEST(VoiceMasterMicroTunerTest, AuthoredTrackGlobalUsesCurrentBassThenExplicitKey) {
    constexpr int length = 2 * kFs;
    constexpr std::uint64_t revision = 8;
    Stereo source(length), timelineOutput(length), providerOutput(length);
    generate(source, 440.0);
    const auto vocal = makeTimeline(length, 10.0); // A4 + 10 cents.
    InMemoryModulationProvider vocalProvider(vocal);
    MicroTunerConfig config{.followAmount01 = 0.5F,
                            .fusionFrictionCents = 6.0F,
                            .justIntonation = true,
                            .applyAuthoredCommand = true};
    const auto harmonyConfig =
        HarmonicContextTimeline::Config{.sourceLength = length, .revision = revision};
    const auto count = HarmonicContextTimeline::frameCountFor(harmonyConfig);
    ASSERT_TRUE(count);
    for (const auto &[bass, key, expectedRevision, correction] :
         std::array{std::tuple{49, 2, revision, -13.686286}, // A to C#, Bass wins over D.
                    std::tuple{61, 2, revision, -13.686286}, // Same pitch class an octave up.
                    std::tuple{-1, 4, revision, 1.955001},   // A to E using the explicit key.
                    std::tuple{-1, 1, revision, -13.686286},
                    std::tuple{-1, 5, revision, 13.686286}, // A to F, opposite sign.
                    std::tuple{-1, -1, revision, 0.0},      // No valid anchor.
                    std::tuple{49, 2, revision + 1, 0.0}}) {
        std::vector<HarmonicContextFrame> frames(*count);
        for (std::size_t i = 0; i < frames.size(); ++i) {
            frames[i] = {
                .frameIndex = HarmonicContextTimeline::kWindow +
                              static_cast<std::int64_t>(i) * HarmonicContextTimeline::kHop,
                .revision = revision,
                .bassMidiNote = bass,
                .validFlags = (key >= 0 ? HarmonicContextFrame::ValidKey : 0U) |
                              (bass >= 0 ? HarmonicContextFrame::ValidBass : 0U),
                .keyRoot = static_cast<std::uint8_t>(std::max(key, 0)),
                .scale = key >= 0 ? Scale::Major : Scale::Unknown,
            };
        }
        const auto harmony = HarmonicContextTimeline::create(harmonyConfig, std::move(frames));
        ASSERT_TRUE(harmony);
        InMemoryHarmonicProvider harmonicProvider(*harmony);
        VoiceMasterMicroTuner tuner(config, &harmonicProvider, expectedRevision);
        ASSERT_EQ(tuner.render(source.buffers(timelineOutput), vocal, 7),
                  PitchRenderStatus::Complete);
        const double expected = 0.5 * (10 + 6 + correction);
        EXPECT_NEAR(tuner.currentShiftCents(), expected, 0.002);
        const auto samples = std::span(timelineOutput.left).subspan(kFs, kFs / 2);
        const auto fitted = measure::refine(samples, 440.0 * std::exp2(expected / 1200));
        EXPECT_NEAR(measure::cents(fitted.hz, 440.0), expected, 0.5);
        ASSERT_EQ(tuner.render(source.buffers(providerOutput), vocalProvider, 7),
                  PitchRenderStatus::Complete);
        EXPECT_TRUE(identical(providerOutput.left, timelineOutput.left));
        EXPECT_TRUE(identical(providerOutput.right, timelineOutput.right));
    }
}

TEST(VoiceMasterMicroTunerTest, AuthoredSlewIgnoresWholeTonePortamento) {
    // Documented stimulus: 200 cents over 120 ms and two seconds on the new note.
    // Keep the singer's +17 cent intonation on both stable notes.
    constexpr int slideStart = kFs;
    constexpr int slideEnd = slideStart + kFs * 120 / 1000;
    constexpr int deadline = slideEnd + kFs * 400 / 1000;
    constexpr int length = slideEnd + 2 * kFs;
    constexpr double cents = 17.0;
    std::vector<float> vocal(length);
    double phase = 0;
    for (int i = 0; i < length; ++i) {
        const double slide =
            std::clamp(static_cast<double>(i - slideStart) / (slideEnd - slideStart), 0.0, 1.0);
        phase += measure::kTurn * 440.0 * std::exp2((cents + 200.0 * slide) / 1200.0) / kFs;
        vocal[i] = static_cast<float>(0.5 * std::sin(phase));
    }
    const auto modulation = M5FeatureExtractor{}.extract(7, vocal);
    ASSERT_TRUE(modulation.valid());
    TimelineReader reader(modulation, 7);
    MicroTunerControlConfig config{};
    config.authored.emplace();
    MicroTunerControl control(config);
    double before = 0;
    double peakDuringSlide = 0;
    double atDeadline = 0;
    for (int i = 0; i < length; ++i) {
        if (i % 512 == 0)
            control.update(reader.read(i), i);
        const auto shift = control.tick();
        if (i == slideStart - 1)
            before = shift;
        if (i >= slideStart && i < slideEnd)
            peakDuringSlide = std::max(peakDuringSlide, std::abs(shift - before));
        if (i == deadline)
            atDeadline = shift;
    }
    EXPECT_NEAR(before, cents, 1.0);
    RecordProperty("slide_peak_change_cents", testing::PrintToString(peakDuringSlide));
    RecordProperty("deadline_error_cents", testing::PrintToString(atDeadline - cents));
    EXPECT_LE(peakDuringSlide, 5.0);
    EXPECT_NEAR(atDeadline, cents, 1.0);

    constexpr double bassHz = 110;
    Stereo bass(length), output(length);
    generate(bass, bassHz);
    VoiceMasterMicroTuner tuner({.applyAuthoredCommand = true});
    ASSERT_EQ(tuner.render(bass.buffers(output), modulation, 7), PitchRenderStatus::Complete);
    const auto samples = std::span(output.left).subspan(deadline, kFs / 4);
    const auto fitted = measure::refine(samples, bassHz * std::exp2(cents / 1200));
    EXPECT_NEAR(measure::cents(fitted.hz, bassHz), cents, 1.0);
    double peakStep = 0;
    for (int i = slideStart; i <= deadline; ++i) {
        peakStep =
            std::max(peakStep, std::abs(static_cast<double>(output.left[i]) - output.left[i - 1]));
    }
    const double stableToneStep = 0.5 * std::sin(measure::kTurn * fitted.hz / (2 * kFs));
    RecordProperty("slide_peak_step_ratio", testing::PrintToString(peakStep / stableToneStep));
    EXPECT_LE(peakStep, 1.25 * stableToneStep);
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

TEST(M5RenderSessionTest, PartitionBoundariesMatchWholeRenderBitExactly) {
    constexpr std::size_t frames = 49153;
    Stereo input(frames), expected(frames);
    generate(input, 220, 0.7, 0.2, 440);
    input.left[12003] += 0.8f;
    input.right[32017] -= 0.6f;
    FixedTrajectory cents{25.0};
    const PitchShiftKernel::Trajectory trajectory{&cents, FixedTrajectory::read};
    ASSERT_EQ(PitchShiftKernel::render(input.buffers(expected), trajectory),
              PitchRenderStatus::Complete);

    SessionInput source{input.left, input.right};
    const auto partitions =
        std::array<std::size_t, 12>{1, 64, 128, 256, 511, 512, 1024, 4096, 997, 17, 3073, 83};
    for (const auto partition : partitions) {
        SCOPED_TRACE(partition);
        Stereo actual(frames);
        M5RenderSession session(frames, {&source, readSessionInput}, trajectory);
        std::size_t first = 0;
        while (first < frames) {
            const auto count = std::min(partition, frames - first);
            const auto status = session.read(std::span(actual.left).subspan(first, count),
                                             std::span(actual.right).subspan(first, count));
            ASSERT_EQ(status, M5RenderSession::Status::Complete);
            first += count;
        }
        EXPECT_EQ(session.position(), static_cast<std::int64_t>(frames));
        EXPECT_TRUE(identical(expected.left, actual.left));
        EXPECT_TRUE(identical(expected.right, actual.right));
    }
}

TEST(M5RenderSessionTest, IrregularPartitionsMatchWholeRenderForChangingCommands) {
    constexpr std::size_t frames = 2 * kFs + 1237;
    Stereo input(frames);
    generate(input, 330, -1); // Anti-phase stereo.
    input.left[100] = 1.0f;   // Impulses inside the initial padding window and later.
    input.right[100] = -1.0f;
    input.left[30001] += 0.9f;
    input.left.back() = -0.5f;
    const std::array<PitchShiftKernel::Trajectory, 3> trajectories{
        PitchShiftKernel::Trajectory{nullptr, varyingCents},
        PitchShiftKernel::Trajectory{nullptr, [](void *, std::int64_t) noexcept { return -50.0; }},
        PitchShiftKernel::Trajectory{},
    };
    const std::array<std::size_t, 9> irregular{4096, 1, 7, 511, 513, 2048, 3, 4095, 64};
    SessionInput source{input.left, input.right};
    for (std::size_t t = 0; t < trajectories.size(); ++t) {
        SCOPED_TRACE(t);
        Stereo expected(frames), actual(frames);
        ASSERT_EQ(PitchShiftKernel::render(input.buffers(expected), trajectories[t]),
                  PitchRenderStatus::Complete);
        M5RenderSession session(static_cast<std::int64_t>(frames), {&source, readSessionInput},
                                trajectories[t]);
        for (std::size_t first = 0, step = 0; first < frames; ++step) {
            const auto count = std::min(irregular[step % irregular.size()], frames - first);
            ASSERT_EQ(session.read(std::span(actual.left).subspan(first, count),
                                   std::span(actual.right).subspan(first, count)),
                      M5RenderSession::Status::Complete);
            first += count;
        }
        EXPECT_TRUE(identical(expected.left, actual.left));
        EXPECT_TRUE(identical(expected.right, actual.right));
        if (!trajectories[t].centsAt) {
            EXPECT_TRUE(identical(input.left, actual.left));
            EXPECT_TRUE(identical(input.right, actual.right));
        }
    }
}

TEST(M5RenderSessionTest, RejectsInvalidRequestsAndFailuresAreTerminal) {
    constexpr std::size_t frames = 9000;
    Stereo input(frames), output(frames);
    generate(input, 440);
    SessionInput source{input.left, input.right};
    FixedTrajectory cents{20.0};
    const PitchShiftKernel::Trajectory trajectory{&cents, FixedTrajectory::read};
    auto left = std::span(output.left);
    auto right = std::span(output.right);

    M5RenderSession negative(-1, {&source, readSessionInput});
    EXPECT_EQ(negative.read(left.first(1), right.first(1)), M5RenderSession::Status::InvalidRange);
    M5RenderSession missing(10, {});
    EXPECT_EQ(missing.read(left.first(1), right.first(1)), M5RenderSession::Status::InvalidRange);

    M5RenderSession session(frames, {&source, readSessionInput}, trajectory);
    EXPECT_EQ(session.read(left.first(4097), right.first(4097)),
              M5RenderSession::Status::InvalidRange);
    EXPECT_EQ(session.read(left.first(2), right.first(3)), M5RenderSession::Status::InvalidRange);
    EXPECT_EQ(session.read(left.first(8), left.subspan(4, 8)),
              M5RenderSession::Status::InvalidRange);
    EXPECT_EQ(session.position(), 0); // Rejected requests leave the session usable.
    ASSERT_EQ(session.read(left.first(4000), right.first(4000)), M5RenderSession::Status::Complete);
    ASSERT_EQ(session.read(left.subspan(4000, 4000), right.subspan(4000, 4000)),
              M5RenderSession::Status::Complete);
    EXPECT_EQ(session.read(left.subspan(8000, 1001), right.subspan(8000, 1001)),
              M5RenderSession::Status::InvalidRange); // Past the end.

    std::atomic_bool stop{true};
    M5RenderSession cancelled(frames, {&source, readSessionInput}, trajectory);
    EXPECT_EQ(cancelled.read(left.first(16), right.first(16), {&stop}),
              M5RenderSession::Status::Cancelled);
    stop.store(false);
    EXPECT_EQ(cancelled.read(left.first(16), right.first(16), {&stop}),
              M5RenderSession::Status::Cancelled);

    // The source reports a failure once the read passes 5000 frames.
    SessionInput shortSource{std::span(input.left).first(5000), std::span(input.right).first(5000)};
    for (const auto shifted : {false, true}) {
        SCOPED_TRACE(shifted);
        M5RenderSession failing(frames, {&shortSource, readSessionInput},
                                shifted ? trajectory : PitchShiftKernel::Trajectory{});
        auto status = M5RenderSession::Status::Complete;
        for (std::size_t first = 0; first < frames && status == M5RenderSession::Status::Complete;
             first += 1000)
            status = failing.read(left.subspan(first, 1000), right.subspan(first, 1000));
        EXPECT_EQ(status, M5RenderSession::Status::SourceFailed);
        EXPECT_EQ(failing.read(left.first(1), right.first(1)),
                  M5RenderSession::Status::SourceFailed);
    }
}

TEST(M5RenderSessionTest, MicroTunerContinuousMatchesRender) {
    constexpr std::int64_t frames = 3 * kFs;
    Stereo input(frames);
    generate(input, 440, 0.37, 0.7);
    input.left[17000] += 0.7f;
    const auto step = makeTimeline(frames + 6000, 25, true);
    const auto acquireLoss = lossTimeline(frames + 6000, -30, 20000, 90000);
    ASSERT_TRUE(step.valid());
    ASSERT_TRUE(acquireLoss.valid());
    MicroTunerConfig neutralConfig;
    neutralConfig.followAmount01 = 0;
    struct Case {
        const ModulationTimeline *timeline;
        MicroTunerConfig config;
        std::uint64_t revision;
        std::int64_t projectStart;
        std::size_t partition;
    };
    const std::array cases{
        Case{&step, {}, 7, 0, 4096},           Case{&step, {}, 7, 0, 777},
        Case{&step, {}, 7, 6000, 1},           Case{&acquireLoss, {}, 7, 0, 513},
        Case{&acquireLoss, {}, 7, 3001, 4096}, Case{&step, neutralConfig, 7, 0, 999},
        Case{&step, {}, 8, 0, 4096},
    };
    SessionInput source{input.left, input.right};
    for (std::size_t c = 0; c < cases.size(); ++c) {
        SCOPED_TRACE(c);
        const auto &k = cases[c];
        VoiceMasterMicroTuner whole(k.config), continuous(k.config);
        Stereo expected(frames), actual(frames);
        ASSERT_EQ(whole.render(input.buffers(expected), *k.timeline, k.revision, k.projectStart),
                  PitchRenderStatus::Complete);
        SessionSink sink{actual};
        ASSERT_EQ(continuous.renderContinuous({&source, readSessionInput},
                                              {&sink, SessionSink::write}, frames, *k.timeline,
                                              k.revision, k.projectStart, k.partition),
                  PitchRenderStatus::Complete);
        EXPECT_EQ(sink.next, frames);
        EXPECT_TRUE(identical(expected.left, actual.left));
        EXPECT_TRUE(identical(expected.right, actual.right));
        EXPECT_EQ(whole.currentShiftCents(), continuous.currentShiftCents());
        EXPECT_EQ(whole.estimatedCenterCents(), continuous.estimatedCenterCents());
        if (c >= 5) { // Exact neutral paths.
            EXPECT_TRUE(identical(input.left, actual.left));
            EXPECT_TRUE(identical(input.right, actual.right));
        }
    }
}

TEST(M5RenderSessionTest, MicroTunerContinuousRejectsAndPropagatesFailures) {
    constexpr std::int64_t frames = 20000;
    Stereo input(frames), output(frames);
    generate(input, 440);
    const auto timeline = makeTimeline(frames, 25);
    SessionInput source{input.left, input.right};
    VoiceMasterMicroTuner tuner;
    SessionSink sink{output};
    const RenderStereoSink writer{&sink, SessionSink::write};
    EXPECT_EQ(
        tuner.renderContinuous({&source, readSessionInput}, writer, frames, timeline, 7, 0, 0),
        PitchRenderStatus::InvalidRange);
    EXPECT_EQ(
        tuner.renderContinuous({&source, readSessionInput}, writer, frames, timeline, 7, 0, 4097),
        PitchRenderStatus::InvalidRange);
    EXPECT_EQ(tuner.renderContinuous({}, writer, frames, timeline, 7),
              PitchRenderStatus::InvalidBuffers);
    EXPECT_EQ(tuner.renderContinuous({&source, readSessionInput}, writer, frames, timeline, 7, -1),
              PitchRenderStatus::InvalidRange);
    EXPECT_EQ(sink.next, 0);

    sink.failAt = 8192;
    EXPECT_EQ(
        tuner.renderContinuous({&source, readSessionInput}, writer, frames, timeline, 7, 0, 4096),
        PitchRenderStatus::InvalidBuffers);
    EXPECT_EQ(tuner.currentShiftCents(), 0); // State is committed only on completion.

    std::atomic_bool stop{true};
    SessionSink cancelledSink{output};
    EXPECT_EQ(tuner.renderContinuous({&source, readSessionInput},
                                     {&cancelledSink, SessionSink::write}, frames, timeline, 7, 0,
                                     4096, {&stop}),
              PitchRenderStatus::Cancelled);
    EXPECT_EQ(cancelledSink.next, 0);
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
