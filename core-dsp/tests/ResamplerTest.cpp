#include "dsp/Resampler.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numbers>
#include <random>
#include <vector>

#include <gtest/gtest.h>

namespace {

// Evaluate the Kaiser-windowed sinc directly at the requested source position.
// Normalize over the full kernel support, then treat missing PCM as zero.
double ReferenceSample(const std::vector<float> &input, double position, double cutoff) {
    constexpr int radius = 48;
    constexpr double beta = 8.6;
    const auto center = static_cast<std::int64_t>(std::floor(position));
    double sum = 0.0;
    double weighted = 0.0;
    for (std::int64_t index = center - radius; index <= center + radius; ++index) {
        const double distance = position - static_cast<double>(index);
        if (std::abs(distance) >= radius) {
            continue;
        }
        const double relative = distance / radius;
        const double angle = 2.0 * std::numbers::pi * cutoff * distance;
        const double sinc = angle == 0.0 ? 1.0 : std::sin(angle) / angle;
        // The constant I0(beta) cancels in the normalization.
        const double weight =
            sinc * std::cyl_bessel_i(0.0, beta * std::sqrt(1.0 - relative * relative));
        sum += weight;
        if (index >= 0 && index < static_cast<std::int64_t>(input.size())) {
            weighted += weight * input[index];
        }
    }
    return weighted / sum;
}

// Allow for 1/512-phase linear interpolation, float coefficients and the
// outermost tap omitted by the fixed 96-tap window at fractional positions.
constexpr double kMaxReferenceError = 3e-5;

double GoertzelMagnitude(const std::vector<float> &signal, std::size_t k) {
    const std::size_t n = signal.size();
    if (n == 0) {
        return 0.0;
    }
    const double w = 2.0 * 3.14159265358979323846 * static_cast<double>(k) / static_cast<double>(n);
    const double coeff = 2.0 * std::cos(w);
    double s1 = 0.0;
    double s2 = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double s0 = static_cast<double>(signal[i]) + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    const double magnitude = std::sqrt(s1 * s1 + s2 * s2 - coeff * s1 * s2);
    return magnitude / static_cast<double>(n);
}

} // namespace

TEST(ResamplerTest, ResamplerPhaseWrapDoesNotJump) {
    constexpr std::int64_t inFrames = 4096;
    constexpr std::int64_t source = 44117;
    constexpr std::int64_t target = 48000;
    std::vector<float> input(inFrames);
    for (std::int64_t n = 0; n < inFrames; ++n) {
        input[n] = static_cast<float>(std::sin(0.9 * n));
    }

    dsp::Resampler resampler;
    resampler.prepare(source, target, 1);
    const auto outFrames = resampler.outputFramesFor(inFrames);
    std::vector<float> output(outFrames);
    ASSERT_EQ(resampler.process(input.data(), inFrames, output.data(), outFrames), outFrames);

    for (std::int64_t m = 2187; m <= 2189; ++m) {
        const double position = static_cast<double>(m * source) / target;
        const double expected = ReferenceSample(input, position, 0.45);
        std::cout << std::setprecision(10) << "frame " << m << ": output=" << output[m]
                  << ", reference=" << expected << ", absError=" << std::abs(output[m] - expected)
                  << '\n';
        EXPECT_NEAR(output[m], expected, kMaxReferenceError) << "frame " << m;
    }
}

TEST(ResamplerTest, ResamplerFractionalPhaseBoundaryIsContinuous) {
    struct RateCase {
        std::uint32_t source;
        std::uint32_t target;
        std::int64_t inFrames;
        bool reachesLastPhaseBin;
    };
    // The coprime rates hit the last phase bin, including near the end of
    // these inputs. 147/160 and 160/147 skip it; 2:1 and 1:1 land on phase 0.
    constexpr RateCase cases[] = {{44100, 48000, 4099, false}, {48000, 44100, 4099, false},
                                  {44117, 48000, 2012, true},  {48000, 44117, 2053, true},
                                  {96000, 48000, 4099, false}, {48000, 48000, 4099, false}};
    for (const auto &[source, target, inFrames, reachesLastPhaseBin] : cases) {
        SCOPED_TRACE(::testing::Message() << source << " -> " << target);
        const double ratio = static_cast<double>(target) / source;
        const double cutoff = 0.45 * std::min(1.0, ratio);
        std::vector<float> input(inFrames);
        for (std::int64_t n = 0; n < inFrames; ++n) {
            const double t = static_cast<double>(n) / source;
            input[n] =
                static_cast<float>(0.6 * std::sin(2.0 * std::numbers::pi * 1100.0 * t + 0.3) +
                                   0.4 * std::sin(2.0 * std::numbers::pi * 6700.0 * t));
        }

        dsp::Resampler resampler;
        resampler.prepare(source, target, 1);
        const std::int64_t outFrames = std::llround(inFrames * ratio);
        ASSERT_EQ(resampler.outputFramesFor(inFrames), outFrames);
        constexpr float guard = -99.0F;
        std::vector<float> output(outFrames + 2, std::numeric_limits<float>::quiet_NaN());
        output.front() = output.back() = guard;
        ASSERT_EQ(resampler.process(input.data(), inFrames, output.data() + 1, outFrames),
                  outFrames);
        EXPECT_EQ(output.front(), guard);
        EXPECT_EQ(output.back(), guard);

        double maxAbsError = 0.0;
        double sumSquaredError = 0.0;
        double maxStepError = 0.0;
        double previousError = 0.0;
        int lastPhaseFrames = 0;
        for (std::int64_t m = 0; m < outFrames; ++m) {
            const std::int64_t positionNumerator = m * source;
            const double position = static_cast<double>(positionNumerator) / target;
            const double expected =
                source == target ? input[m] : ReferenceSample(input, position, cutoff);
            const double actual = output[m + 1];
            ASSERT_TRUE(std::isfinite(actual)) << "frame " << m;
            const double error = actual - expected;
            maxAbsError = std::max(maxAbsError, std::abs(error));
            sumSquaredError += error * error;
            if (m > 0) {
                // Compare adjacent PCM steps, including transitions across a source frame.
                maxStepError = std::max(maxStepError, std::abs(error - previousError));
            }
            previousError = error;
            if ((positionNumerator % target) * 512 >= 511LL * target) {
                ++lastPhaseFrames;
            }
        }

        const double rmsError = std::sqrt(sumSquaredError / outFrames);
        std::cout << source << " -> " << target << ": maxAbsError=" << maxAbsError
                  << ", rmsError=" << rmsError << ", maxStepError=" << maxStepError
                  << ", lastPhaseFrames=" << lastPhaseFrames << '\n';
        EXPECT_EQ(lastPhaseFrames > 0, reachesLastPhaseBin);
        EXPECT_LE(maxAbsError, kMaxReferenceError);
        EXPECT_LE(rmsError, 1.5e-5);
        EXPECT_LE(maxStepError, 2.0 * kMaxReferenceError);
    }
}

TEST(ResamplerTest, OneKilohertz44kTo48kPreservesAmplitude) {
    const std::size_t inFrames = 44100;
    const double freq = 1000.0;
    std::vector<float> input(inFrames);
    for (std::size_t i = 0; i < inFrames; ++i) {
        input[i] = 0.5F * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * freq *
                                                      static_cast<double>(i) / 44100.0));
    }

    dsp::Resampler resampler;
    resampler.prepare(44100, 48000, 1);
    EXPECT_EQ(resampler.outputFramesFor(44100), 48000);

    const std::int64_t outFrames = resampler.outputFramesFor(static_cast<std::int64_t>(inFrames));
    std::vector<float> output(static_cast<std::size_t>(outFrames));
    const std::int64_t written = resampler.process(
        input.data(), static_cast<std::int64_t>(inFrames), output.data(), outFrames);
    EXPECT_EQ(written, 48000);

    // RMS over middle 80%.
    const std::size_t start = static_cast<std::size_t>(outFrames * 0.1);
    const std::size_t end = static_cast<std::size_t>(outFrames * 0.9);
    double sumSq = 0.0;
    std::size_t count = 0;
    std::size_t risingZeroCrossings = 0;
    for (std::size_t i = start; i < end; ++i) {
        sumSq += static_cast<double>(output[i]) * static_cast<double>(output[i]);
        if (output[i - 1] <= 0.0F && output[i] > 0.0F) {
            ++risingZeroCrossings;
        }
        ++count;
    }
    const double rms = std::sqrt(sumSq / static_cast<double>(count));
    const double expectedRms = 0.5 / std::sqrt(2.0);
    const double ratioDb = 20.0 * std::log10(rms / expectedRms);
    EXPECT_LE(std::fabs(ratioDb), 0.1);
    const double measuredHz = static_cast<double>(risingZeroCrossings) * 48000.0 / count;
    EXPECT_NEAR(measuredHz, freq, 1.25); // One crossing at the window boundary.
}

TEST(ResamplerTest, ThirtyKilohertz96kTo48kIsRejected) {
    const std::size_t inFrames = 96000;
    std::vector<float> input(inFrames);
    for (std::size_t i = 0; i < inFrames; ++i) {
        const double t = static_cast<double>(i) / 96000.0;
        input[i] = 0.5F * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * 1000.0 * t)) +
                   0.5F * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * 30000.0 * t));
    }

    dsp::Resampler resampler;
    resampler.prepare(96000, 48000, 1);
    const std::int64_t outFrames = resampler.outputFramesFor(static_cast<std::int64_t>(inFrames));
    EXPECT_EQ(outFrames, 48000);
    std::vector<float> output(static_cast<std::size_t>(outFrames));
    const std::int64_t written = resampler.process(
        input.data(), static_cast<std::int64_t>(inFrames), output.data(), outFrames);
    EXPECT_EQ(written, 48000);

    // Alias bin 18000 (30 kHz -> 18 kHz).
    const double aliasMag = GoertzelMagnitude(output, 18000);
    const double aliasDb = 20.0 * std::log10(aliasMag + 1e-12);
    EXPECT_LE(aliasDb, -60.0);

    // Control 1 kHz component.
    const double controlMag = GoertzelMagnitude(output, 1000);
    const double controlDb = 20.0 * std::log10(controlMag + 1e-12);
    const double expectedControlDb = 20.0 * std::log10(0.25);
    EXPECT_LE(std::fabs(controlDb - expectedControlDb), 0.1);
}

TEST(ResamplerTest, EqualRatesAreBitExact) {
    const std::size_t frames = 1024;
    std::vector<float> input(frames * 2);
    std::mt19937 rng(12345);
    std::uniform_real_distribution<float> dist(-1.0F, 1.0F);
    for (auto &v : input) {
        v = dist(rng);
    }

    dsp::Resampler resampler;
    resampler.prepare(48000, 48000, 2);

    std::vector<float> output(frames * 2);
    const std::int64_t written =
        resampler.process(input.data(), static_cast<std::int64_t>(frames), output.data(),
                          static_cast<std::int64_t>(frames));
    EXPECT_EQ(written, static_cast<std::int64_t>(frames));
    EXPECT_EQ(std::memcmp(output.data(), input.data(), frames * 2 * sizeof(float)), 0);
}

TEST(ResamplerTest, InsufficientOutputBufferReturnsMinusOne) {
    const std::size_t frames = 1000;
    std::vector<float> input(frames, 0.25F);
    dsp::Resampler resampler;
    resampler.prepare(44100, 48000, 1);
    const std::int64_t needed = resampler.outputFramesFor(static_cast<std::int64_t>(frames));
    std::vector<float> output(static_cast<std::size_t>(needed));
    const float sentinel = -999.0F;
    std::fill(output.begin(), output.end(), sentinel);
    const std::int64_t written = resampler.process(input.data(), static_cast<std::int64_t>(frames),
                                                   output.data(), needed - 1);
    EXPECT_EQ(written, -1);
    for (float v : output) {
        EXPECT_EQ(v, sentinel);
    }
}

TEST(ResamplerTest, MonoAndStereoChannelsAreIndependent) {
    const std::size_t frames = 4096;
    std::vector<float> input(frames * 2);
    for (std::size_t i = 0; i < frames; ++i) {
        input[i * 2] = 0.3F * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * 200.0 *
                                                          static_cast<double>(i) / 44100.0));
        input[i * 2 + 1] = 0.7F * static_cast<float>(std::sin(2.0 * 3.14159265358979323846 * 800.0 *
                                                              static_cast<double>(i) / 44100.0));
    }

    dsp::Resampler resampler;
    resampler.prepare(44100, 48000, 2);
    const std::int64_t outFrames = resampler.outputFramesFor(static_cast<std::int64_t>(frames));
    std::vector<float> output(static_cast<std::size_t>(outFrames) * 2);
    const std::int64_t written = resampler.process(input.data(), static_cast<std::int64_t>(frames),
                                                   output.data(), outFrames);
    EXPECT_EQ(written, outFrames);

    // RMS L
    double sumL = 0, sumR = 0;
    for (std::int64_t i = 0; i < outFrames; ++i) {
        sumL += output[i * 2] * output[i * 2];
        sumR += output[i * 2 + 1] * output[i * 2 + 1];
    }
    const double rmsL = std::sqrt(sumL / outFrames);
    const double rmsR = std::sqrt(sumR / outFrames);
    EXPECT_NEAR(rmsL, 0.3 / std::sqrt(2.0), 0.02);
    EXPECT_NEAR(rmsR, 0.7 / std::sqrt(2.0), 0.02);
}

TEST(ResamplerTest, SilenceAndDcAreFinite) {
    const std::size_t frames = 2048;
    std::vector<float> zeros(frames, 0.0F);
    dsp::Resampler resampler;
    resampler.prepare(44100, 48000, 1);
    const std::int64_t outFrames = resampler.outputFramesFor(static_cast<std::int64_t>(frames));
    std::vector<float> output(static_cast<std::size_t>(outFrames));
    resampler.process(zeros.data(), static_cast<std::int64_t>(frames), output.data(), outFrames);
    for (float v : output) {
        EXPECT_EQ(v, 0.0F);
    }

    std::vector<float> dc(frames, 0.25F);
    std::vector<float> out2(static_cast<std::size_t>(outFrames));
    resampler.process(dc.data(), static_cast<std::int64_t>(frames), out2.data(), outFrames);
    for (float v : out2) {
        EXPECT_TRUE(std::isfinite(v));
    }
    EXPECT_NEAR(out2.back(), 0.25F, 0.01F);
}
