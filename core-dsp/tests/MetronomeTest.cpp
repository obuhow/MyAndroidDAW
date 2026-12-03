#include "dsp/Metronome.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr std::size_t kMaxTestBlockFrames = 1024;
constexpr std::int64_t kFramesPerBeatAt120Bpm = 24'000;

std::vector<std::int64_t> collectClickOnsets(dsp::Metronome &metronome, std::int64_t totalFrames,
                                             std::size_t blockFrames) {
    std::vector<std::int64_t> onsets;
    std::array<float, 2 * kMaxTestBlockFrames> buffer{};
    float previousSample = 0.0F;

    for (std::int64_t blockStart = 0; blockStart < totalFrames;) {
        const auto count = static_cast<std::size_t>(std::min<std::int64_t>(
            static_cast<std::int64_t>(blockFrames), totalFrames - blockStart));
        std::fill_n(buffer.begin(), 2 * count, 0.0F);
        metronome.mixIntoStereo(buffer.data(), count, blockStart);

        for (std::size_t frame = 0; frame < count; ++frame) {
            const float sample = buffer[2 * frame];
            const std::int64_t absoluteFrame = blockStart + static_cast<std::int64_t>(frame);
            if (sample != 0.0F && previousSample == 0.0F) {
                onsets.push_back(absoluteFrame - 1);
            }
            previousSample = sample;
        }
        blockStart += static_cast<std::int64_t>(count);
    }
    return onsets;
}

struct ClickStats {
    float peak = 0.0F;
    int zeroCrossings = 0;
};

ClickStats measureClick(std::uint32_t numerator, std::int64_t beatIndex) {
    dsp::Metronome metronome;
    metronome.prepare(48000.0);
    metronome.setBpm(120.0);
    metronome.setTimeSignature({numerator, 4});
    metronome.setGain(1.0F);
    metronome.setEnabled(true);

    std::array<float, 2 * 960> output{};
    metronome.mixIntoStereo(output.data(), 960, beatIndex * kFramesPerBeatAt120Bpm);

    ClickStats stats;
    for (std::size_t frame = 0; frame < 960; ++frame) {
        const float sample = output[2 * frame];
        stats.peak = std::max(stats.peak, std::abs(sample));
        if (frame > 0) {
            const float previous = output[2 * (frame - 1)];
            if ((previous < 0.0F && sample >= 0.0F) || (previous > 0.0F && sample <= 0.0F)) {
                ++stats.zeroCrossings;
            }
        }
    }
    return stats;
}

TEST(MetronomeTest, DefaultsAndParameterClamping) {
    dsp::Metronome metronome;
    EXPECT_FALSE(metronome.isEnabled());
    EXPECT_DOUBLE_EQ(metronome.bpm(), dsp::kDefaultBpm);
    EXPECT_EQ(metronome.timeSignature().numerator, 4U);
    EXPECT_EQ(metronome.timeSignature().denominator, 4U);
    EXPECT_FLOAT_EQ(metronome.gain(), 0.5F);

    metronome.setEnabled(true);
    metronome.setBpm(10.0);
    metronome.setTimeSignature({0, 3});
    metronome.setGain(-1.0F);
    EXPECT_TRUE(metronome.isEnabled());
    EXPECT_DOUBLE_EQ(metronome.bpm(), dsp::kMinBpm);
    EXPECT_EQ(metronome.timeSignature().numerator, 1U);
    EXPECT_EQ(metronome.timeSignature().denominator, 4U);
    EXPECT_FLOAT_EQ(metronome.gain(), 0.0F);

    metronome.setBpm(400.0);
    metronome.setTimeSignature({20, 8});
    metronome.setGain(2.0F);
    EXPECT_DOUBLE_EQ(metronome.bpm(), dsp::kMaxBpm);
    EXPECT_EQ(metronome.timeSignature().numerator, 16U);
    EXPECT_EQ(metronome.timeSignature().denominator, 8U);
    EXPECT_FLOAT_EQ(metronome.gain(), 1.0F);

    metronome.setBpm(std::numeric_limits<double>::quiet_NaN());
    metronome.setGain(std::numeric_limits<float>::quiet_NaN());
    EXPECT_DOUBLE_EQ(metronome.bpm(), dsp::kDefaultBpm);
    EXPECT_FLOAT_EQ(metronome.gain(), 0.0F);
}

TEST(MetronomeTest, DisabledInvalidAndEmptyCallsDoNotModifyOutput) {
    dsp::Metronome metronome;
    metronome.prepare(48000.0);
    std::array<float, 16> output{};
    output.fill(0.25F);
    const auto original = output;

    metronome.setEnabled(false);
    metronome.mixIntoStereo(output.data(), output.size() / 2, 0);
    EXPECT_EQ(output, original);

    metronome.setEnabled(true);
    metronome.mixIntoStereo(output.data(), output.size() / 2, -1);
    EXPECT_EQ(output, original);
    metronome.mixIntoStereo(output.data(), 0, 0);
    EXPECT_EQ(output, original);
    metronome.mixIntoStereo(nullptr, output.size() / 2, 0);
    EXPECT_EQ(output, original);
}

TEST(MetronomeTest, DisablingResetsActiveClickWithoutTouchingOutput) {
    dsp::Metronome metronome;
    metronome.prepare(48000.0);
    metronome.setEnabled(true);

    std::array<float, 64> click{};
    metronome.mixIntoStereo(click.data(), click.size() / 2, 0);

    std::array<float, 64> muted{};
    muted.fill(0.125F);
    const auto original = muted;
    metronome.setEnabled(false);
    metronome.mixIntoStereo(muted.data(), muted.size() / 2, 32);
    EXPECT_EQ(muted, original);

    std::array<float, 64> resumed{};
    metronome.setEnabled(true);
    metronome.mixIntoStereo(resumed.data(), resumed.size() / 2, 1000);
    EXPECT_EQ(resumed, (std::array<float, 64>{}));
}

TEST(MetronomeTest, ClickOnsetsAreSampleAccurateForIrregularBlockSizes) {
    constexpr std::array<std::size_t, 4> blockSizes{192, 256, 511, 1024};
    constexpr std::array<std::int64_t, 5> expectedOnsets{0, 24'000, 48'000, 72'000, 96'000};

    for (const std::size_t blockSize : blockSizes) {
        dsp::Metronome metronome;
        metronome.prepare(48000.0);
        metronome.setBpm(120.0);
        metronome.setTimeSignature({4, 4});
        metronome.setEnabled(true);

        const auto onsets = collectClickOnsets(metronome, 98'000, blockSize);
        ASSERT_EQ(onsets.size(), expectedOnsets.size()) << "blockSize=" << blockSize;
        for (std::size_t index = 0; index < expectedOnsets.size(); ++index) {
            EXPECT_EQ(onsets[index], expectedOnsets[index])
                << "blockSize=" << blockSize << ", click=" << index;
        }
    }
}

TEST(MetronomeTest, FractionalBeatLengthDoesNotDriftDuringSixtySeconds) {
    constexpr double sampleRate = 48000.0;
    constexpr double bpm = 127.0;
    constexpr std::int64_t totalFrames = 60 * 48'000;
    constexpr double framesPerBeat = sampleRate * 60.0 / bpm;

    dsp::Metronome metronome;
    metronome.prepare(sampleRate);
    metronome.setBpm(bpm);
    metronome.setTimeSignature({4, 4});
    metronome.setEnabled(true);
    const auto onsets = collectClickOnsets(metronome, totalFrames, 511);

    std::vector<std::int64_t> expectedOnsets;
    for (std::int64_t beat = 0;; ++beat) {
        const auto expected =
            static_cast<std::int64_t>(std::llround(static_cast<double>(beat) * framesPerBeat));
        if (expected >= totalFrames) {
            break;
        }
        expectedOnsets.push_back(expected);
    }

    ASSERT_EQ(onsets.size(), expectedOnsets.size());
    for (std::size_t index = 0; index < onsets.size(); ++index) {
        EXPECT_LE(std::abs(onsets[index] - expectedOnsets[index]), 1) << "click=" << index;
    }
}

TEST(MetronomeTest, StrongBeatHasDistinctAccentInFourFour) {
    const ClickStats accent = measureClick(4, 0);
    for (std::int64_t beat = 1; beat < 4; ++beat) {
        const ClickStats weak = measureClick(4, beat);
        EXPECT_GT(accent.peak, weak.peak * 1.3F);
        EXPECT_GT(accent.zeroCrossings, weak.zeroCrossings);
    }
}

TEST(MetronomeTest, StrongBeatHasDistinctAccentInThreeFour) {
    const ClickStats accent = measureClick(3, 0);
    for (std::int64_t beat = 1; beat < 3; ++beat) {
        const ClickStats weak = measureClick(3, beat);
        EXPECT_GT(accent.peak, weak.peak * 1.3F);
        EXPECT_GT(accent.zeroCrossings, weak.zeroCrossings);
    }
}

TEST(MetronomeTest, SupportsWholeNoteTimeSignature) {
    dsp::Metronome metronome;
    metronome.setTimeSignature({1, 1});
    EXPECT_EQ(metronome.timeSignature().numerator, 1U);
    EXPECT_EQ(metronome.timeSignature().denominator, 1U);

    // A 1/1 beat is a whole note, so the click repeats once per whole note.
    metronome.prepare(48000.0);
    metronome.setBpm(120.0);
    metronome.setTimeSignature({1, 1});
    metronome.setGain(1.0F);
    metronome.setEnabled(true);

    const auto onsets = collectClickOnsets(metronome, 200'000, 511);
    constexpr std::array<std::int64_t, 3> expectedOnsets{0, 96'000, 192'000};
    ASSERT_EQ(onsets.size(), expectedOnsets.size());
    for (std::size_t index = 0; index < expectedOnsets.size(); ++index) {
        EXPECT_EQ(onsets[index], expectedOnsets[index]) << "click=" << index;
    }
}

TEST(MetronomeTest, OutputIsFiniteStereoAdditiveAndBoundedByGain) {
    constexpr float gain = 0.8F;
    dsp::Metronome metronome;
    metronome.prepare(48000.0);
    metronome.setBpm(128.5);
    metronome.setTimeSignature({6, 8});
    metronome.setGain(gain);
    metronome.setEnabled(true);

    std::array<float, 2 * kMaxTestBlockFrames> output{};
    bool finite = true;
    bool channelsMatch = true;
    float peak = 0.0F;
    std::int64_t startFrame = 0;
    for (int block = 0; block < 100; ++block) {
        constexpr std::size_t count = 511;
        output.fill(0.0F);
        metronome.mixIntoStereo(output.data(), count, startFrame);
        for (std::size_t frame = 0; frame < count; ++frame) {
            const float left = output[2 * frame];
            const float right = output[2 * frame + 1];
            finite = finite && std::isfinite(left) && std::isfinite(right);
            channelsMatch = channelsMatch && left == right;
            peak = std::max({peak, std::abs(left), std::abs(right)});
        }
        startFrame += static_cast<std::int64_t>(count);
    }

    EXPECT_TRUE(finite);
    EXPECT_TRUE(channelsMatch);
    EXPECT_GT(peak, 0.0F);
    EXPECT_LE(peak, gain);

    std::array<float, 64> additive{};
    std::array<float, 64> dry{};
    additive.fill(0.25F);
    dry.fill(0.25F);
    dsp::Metronome additiveMetronome;
    additiveMetronome.prepare(48000.0);
    additiveMetronome.setEnabled(true);
    additiveMetronome.mixIntoStereo(additive.data(), additive.size() / 2, 0);
    EXPECT_NE(additive, dry);
    for (const float sample : additive) {
        EXPECT_GE(sample, 0.25F - 0.5F);
        EXPECT_LE(sample, 0.25F + 0.5F);
    }
}

TEST(MetronomeTest, ResetDropsActiveClickTail) {
    dsp::Metronome metronome;
    metronome.prepare(48000.0);
    metronome.setEnabled(true);
    std::array<float, 64> output{};
    metronome.mixIntoStereo(output.data(), output.size() / 2, 0);
    metronome.reset();
    output.fill(0.0F);
    metronome.mixIntoStereo(output.data(), output.size() / 2, 32);
    EXPECT_EQ(output, (std::array<float, 64>{}));
}

TEST(MetronomeTest, ConcurrentParameterUpdatesAreRaceFree) {
    dsp::Metronome metronome;
    metronome.prepare(48000.0);
    metronome.setEnabled(true);

    std::atomic<bool> begin{false};
    std::atomic<bool> done{false};
    std::atomic<bool> samplesFinite{true};
    std::array<float, 2 * 511> buffer{};

    std::thread audioThread([&] {
        while (!begin.load(std::memory_order_relaxed)) {
            std::this_thread::yield();
        }
        std::int64_t startFrame = 0;
        while (!done.load(std::memory_order_relaxed)) {
            buffer.fill(0.0F);
            metronome.mixIntoStereo(buffer.data(), 511, startFrame);
            for (const float sample : buffer) {
                if (!std::isfinite(sample)) {
                    samplesFinite.store(false, std::memory_order_relaxed);
                }
            }
            startFrame = (startFrame + 511) % (60 * 48'000);
        }
    });

    std::thread controlThread([&] {
        while (!begin.load(std::memory_order_relaxed)) {
            std::this_thread::yield();
        }
        constexpr std::array<double, 5> bpms{60.0, 127.5, 300.0, 20.0, 128.5};
        constexpr std::array<dsp::TimeSignature, 5> signatures{
            dsp::TimeSignature{4, 4}, dsp::TimeSignature{3, 4}, dsp::TimeSignature{6, 8},
            dsp::TimeSignature{17, 3}, dsp::TimeSignature{1, 16}};
        for (std::size_t iteration = 0; iteration < 4000; ++iteration) {
            metronome.setBpm(bpms[iteration % bpms.size()]);
            metronome.setTimeSignature(signatures[iteration % signatures.size()]);
            metronome.setEnabled(iteration % 7 != 0);
            metronome.setGain(static_cast<float>(iteration % 120) * 0.01F);
            if (iteration % 4 == 0) {
                std::this_thread::yield();
            }
        }
        done.store(true, std::memory_order_relaxed);
    });

    begin.store(true, std::memory_order_relaxed);
    audioThread.join();
    controlThread.join();

    EXPECT_TRUE(samplesFinite.load(std::memory_order_relaxed));
}

TEST(MetronomeTest, PublicApiIsNoexcept) {
    dsp::Metronome metronome;
    static_assert(noexcept(metronome.setEnabled(true)));
    static_assert(noexcept(metronome.setBpm(120.0)));
    static_assert(noexcept(metronome.setTimeSignature({4, 4})));
    static_assert(noexcept(metronome.setGain(0.5F)));
    static_assert(noexcept(metronome.prepare(48000.0)));
    static_assert(noexcept(metronome.reset()));
    static_assert(noexcept(metronome.mixIntoStereo(nullptr, 0, 0)));
    SUCCEED();
}

} // namespace
