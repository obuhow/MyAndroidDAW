#include "dsp/StereoReverb.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr float kPi = 3.14159265358979323846f;

std::vector<float> sineStereo(std::size_t frames, float freqHz, double sampleRate, float amp) {
    std::vector<float> data(2 * frames);
    for (std::size_t i = 0; i < frames; ++i) {
        const float s =
            amp *
            static_cast<float>(std::sin(2.0 * kPi * freqHz * static_cast<double>(i) / sampleRate));
        data[2 * i] = s;
        data[2 * i + 1] = s;
    }
    return data;
}

float peakOf(const std::vector<float> &data) {
    float peak = 0.0f;
    for (const float s : data) {
        peak = std::max(peak, std::abs(s));
    }
    return peak;
}

std::vector<float> tailOf(const dsp::StereoReverb &reverb, std::size_t frames) {
    std::vector<float> tail(2 * frames, 0.0f);
    const_cast<dsp::StereoReverb &>(reverb).processWetStereoInPlace(tail.data(), frames);
    return tail;
}

bool hasNonFinite(const std::vector<float> &data) {
    for (const float s : data) {
        if (!std::isfinite(s)) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST(StereoReverbTest, DisabledZeroesTheBuffer) {
    dsp::StereoReverb reverb;
    reverb.prepare(48000.0);
    reverb.setParams({false, 0.5f, 0.5f, 1.0f, 0.5f});

    std::vector<float> data = sineStereo(480, 440.0f, 48000.0, 0.5f);
    reverb.processWetStereoInPlace(data.data(), data.size() / 2);

    for (const float s : data) {
        EXPECT_EQ(s, 0.0f);
    }
}

TEST(StereoReverbTest, EnabledProducesWetOutput) {
    dsp::StereoReverb reverb;
    reverb.prepare(48000.0);
    reverb.setParams({true, 0.55f, 0.45f, 1.0f, 0.5f});

    std::vector<float> data = sineStereo(4800, 440.0f, 48000.0, 0.5f);
    reverb.processWetStereoInPlace(data.data(), data.size() / 2);

    EXPECT_GT(peakOf(data), 0.0f);
    EXPECT_FALSE(hasNonFinite(data));
}

TEST(StereoReverbTest, SmallDcOffsetDoesNotOverloadWetReturn) {
    constexpr std::size_t rate = 48000;
    constexpr std::size_t frames = 3 * rate;
    // A 1% offset on the send isolates low-frequency buildup in the wet path.
    std::vector<float> wet(frames * 2, 0.01f);
    dsp::StereoReverb reverb;
    reverb.prepare(rate);
    reverb.setParams({true, 0.55f, 0.45f, 1.0f, 0.5f});
    reverb.processWetStereoInPlace(wet.data(), frames);

    ASSERT_FALSE(hasNonFinite(wet));
    const float peak = peakOf(wet);
    EXPECT_GT(peak, 0.0f);
    EXPECT_LE(peak, 1.0f);
    EXPECT_EQ(
        std::count_if(wet.begin(), wet.end(), [](float sample) { return std::abs(sample) > 1.0f; }),
        0);
}

TEST(StereoReverbTest, RoomSizeControlsTailLength) {
    auto tailPeakAfter = [](float roomSize) {
        dsp::StereoReverb reverb;
        reverb.prepare(44100.0);
        reverb.setParams({true, roomSize, 0.2f, 1.0f, 1.0f});

        std::vector<float> data = sineStereo(48000, 440.0f, 44100.0, 0.9f);
        reverb.processWetStereoInPlace(data.data(), data.size() / 2);
        // Feed silence and measure what comes back ~1 s later.
        std::vector<float> tail = tailOf(reverb, 44100);
        return peakOf(tail);
    };

    const float smallRoomTail = tailPeakAfter(0.1f);
    const float bigHallTail = tailPeakAfter(0.95f);

    EXPECT_GT(bigHallTail, smallRoomTail);
    EXPECT_GT(smallRoomTail, 0.0f);
}

TEST(StereoReverbTest, DampingRollsOffTheTail) {
    auto tailEnergyAfter = [](float damping) {
        dsp::StereoReverb reverb;
        reverb.prepare(48000.0);
        reverb.setParams({true, 0.8f, damping, 1.0f, 1.0f});

        std::vector<float> data = sineStereo(48000, 6000.0f, 48000.0, 0.9f);
        reverb.processWetStereoInPlace(data.data(), data.size() / 2);
        std::vector<float> tail = tailOf(reverb, 48000);

        double sum = 0.0;
        for (const float s : tail) {
            sum += static_cast<double>(s) * static_cast<double>(s);
        }
        return sum;
    };

    EXPECT_LT(tailEnergyAfter(0.9f), tailEnergyAfter(0.1f));
}

TEST(StereoReverbTest, WidthZeroCollapsesToMono) {
    dsp::StereoReverb reverb;
    reverb.prepare(48000.0);
    reverb.setParams({true, 0.6f, 0.4f, 0.0f, 1.0f});

    std::vector<float> data = sineStereo(9600, 440.0f, 48000.0, 0.5f);
    reverb.processWetStereoInPlace(data.data(), data.size() / 2);

    for (std::size_t frame = 0; frame < data.size() / 2; ++frame) {
        EXPECT_NEAR(data[2 * frame], data[2 * frame + 1], 1e-6f) << "at frame " << frame;
    }
}

TEST(StereoReverbTest, FullWidthKeepsStereoSpread) {
    dsp::StereoReverb reverb;
    reverb.prepare(44100.0);
    reverb.setParams({true, 0.6f, 0.4f, 1.0f, 1.0f});

    std::vector<float> data = sineStereo(44100, 440.0f, 44100.0, 0.8f);
    reverb.processWetStereoInPlace(data.data(), data.size() / 2);

    // The 23-sample stereo spread must show up as a difference between the
    // channels at some point in the sustain.
    bool differ = false;
    for (std::size_t frame = 2400; frame < 24000; ++frame) {
        if (std::abs(data[2 * frame] - data[2 * frame + 1]) > 1e-4f) {
            differ = true;
            break;
        }
    }
    EXPECT_TRUE(differ);
}

TEST(StereoReverbTest, ResetClearsTheTail) {
    dsp::StereoReverb reverb;
    reverb.prepare(48000.0);
    reverb.setParams({true, 0.9f, 0.2f, 1.0f, 1.0f});

    std::vector<float> data = sineStereo(48000, 440.0f, 48000.0, 0.9f);
    reverb.processWetStereoInPlace(data.data(), data.size() / 2);

    reverb.reset();
    std::vector<float> tail = tailOf(reverb, 4800);
    EXPECT_LT(peakOf(tail), 1e-6f);
}

TEST(StereoReverbTest, NoNaNOrInfOrDenormalsOverLongRun) {
    dsp::StereoReverb reverb;
    reverb.prepare(44100.0);
    reverb.setParams({true, 0.95f, 0.0f, 1.0f, 1.5f});

    std::vector<float> data = sineStereo(44100 * 3, 220.0f, 44100.0, 0.5f);
    reverb.processWetStereoInPlace(data.data(), data.size() / 2);

    EXPECT_FALSE(hasNonFinite(data));
    // The denormal flush guarantees no sample sits in the denormal range
    // after the input stops.
    std::vector<float> tail = tailOf(reverb, 96000);
    EXPECT_FALSE(hasNonFinite(tail));
    for (const float s : tail) {
        if (s != 0.0f) {
            EXPECT_GE(std::abs(s), 1e-20f);
        }
    }
}

TEST(StereoReverbTest, ParamsAreClamped) {
    dsp::StereoReverb reverb;
    reverb.prepare(48000.0);
    reverb.setParams({true, 5.0f, -1.0f, 7.0f, 99.0f});

    const dsp::ReverbParams params = reverb.params();
    EXPECT_FLOAT_EQ(params.roomSize, 1.0f);
    EXPECT_FLOAT_EQ(params.damping, 0.0f);
    EXPECT_FLOAT_EQ(params.width, 1.0f);
    EXPECT_FLOAT_EQ(params.returnGain, 1.5f);
}
