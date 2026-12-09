#include "dsp/FftAnalyzer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <random>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr double kPi = 3.14159265358979323846;

} // namespace

TEST(FftAnalyzerTest, NullptrReturnsFloor) {
    dsp::FftAnalyzer analyzer;
    auto result = analyzer.computeLtas(nullptr, static_cast<std::size_t>(0));
    ASSERT_EQ(result.size(), analyzer.numBins());
    for (float v : result) {
        EXPECT_EQ(v, -120.0f);
    }
}

TEST(FftAnalyzerTest, SineProducesPeak) {
    const int N = 4096;
    const int sr = 48000;
    std::vector<float> input(N);
    const double freq = 1000.0;
    for (int i = 0; i < N; ++i) {
        input[i] = 0.5f * static_cast<float>(std::sin(2.0 * kPi * freq * i / sr));
    }
    dsp::FftAnalyzer::Config cfg;
    cfg.fftSize = 4096;
    cfg.sampleRate = sr;
    cfg.hopSize = 1024;
    dsp::FftAnalyzer analyzer(cfg);
    auto ltas = analyzer.computeLtas(input.data(), input.size());
    ASSERT_EQ(ltas.size(), analyzer.numBins());
    // Find peak bin.
    int peakBin = 0;
    float peakVal = -1000.0f;
    for (std::size_t k = 0; k < ltas.size(); ++k) {
        if (ltas[k] > peakVal) {
            peakVal = ltas[k];
            peakBin = static_cast<int>(k);
        }
    }
    const double peakFreq = static_cast<double>(peakBin) * sr / 4096.0;
    EXPECT_NEAR(peakFreq, freq, 25.0);
    EXPECT_GT(peakVal, -20.0f);
}

TEST(FftAnalyzerTest, DetectProblemZones) {
    const int N = 4096;
    const int sr = 48000;
    std::vector<float> input(N, 0.0f);
    // boom at 200 Hz
    for (int i = 0; i < N; ++i) {
        input[i] += 0.8f * static_cast<float>(std::sin(2.0 * kPi * 200.0 * i / sr));
    }
    dsp::FftAnalyzer analyzer(4096, sr);
    auto ltas = analyzer.computeLtas(input.data(), input.size());
    auto zones = analyzer.detectProblemZones(ltas);
    EXPECT_TRUE(zones.boom_150_300);
}

TEST(FftAnalyzerTest, SpectrogramNonEmpty) {
    std::vector<float> input(8192, 0.1f);
    dsp::FftAnalyzer analyzer;
    analyzer.computeLtas(input.data(), input.size());
    EXPECT_FALSE(analyzer.getSpectrogramFrames().empty());
    EXPECT_FALSE(analyzer.spectrogram().empty());
}

TEST(FftAnalyzerTest, WhiteNoiseHasStableBroadbandSpectrumAtSupportedSizes) {
    constexpr int sampleRate = 48000;
    for (const int fftSize : {2048, 4096}) {
        SCOPED_TRACE(fftSize);
        std::mt19937 rng(0x4d34414eU);
        std::uniform_real_distribution<float> distribution(-1.0f, 1.0f);
        std::vector<float> noise(static_cast<std::size_t>(fftSize) * 96);
        for (float &sample : noise) {
            sample = distribution(rng);
        }

        dsp::FftAnalyzer::Config cfg;
        cfg.fftSize = fftSize;
        cfg.hopSize = fftSize / 4;
        cfg.sampleRate = sampleRate;
        dsp::FftAnalyzer analyzer(cfg);
        const auto shortLtas =
            analyzer.computeLtas(noise.data(), static_cast<std::size_t>(fftSize) * 32);
        const auto longLtas = analyzer.computeLtas(noise);
        ASSERT_EQ(longLtas.size(), static_cast<std::size_t>(fftSize / 2 + 1));
        ASSERT_EQ(analyzer.spectrogram().size(), 4U * 96U - 3U);

        // Averaged linear magnitudes are the implementation's LTAS accumulator.
        // Omit DC/Nyquist: Hann leakage and finite-window edge behavior affect them.
        auto linearMean = [](const std::vector<float> &db, std::size_t first, std::size_t last) {
            double sum = 0.0;
            for (std::size_t k = first; k < last; ++k) {
                sum += std::pow(10.0, static_cast<double>(db[k]) / 20.0);
            }
            return sum / static_cast<double>(last - first);
        };
        const auto first = static_cast<std::size_t>(fftSize / 64);
        const auto last = static_cast<std::size_t>(fftSize / 2 - fftSize / 64);
        const double broadband = linearMean(longLtas, first, last);
        const double lowBand = linearMean(longLtas, first, static_cast<std::size_t>(fftSize / 8));
        const double highBand = linearMean(longLtas, static_cast<std::size_t>(fftSize / 4), last);
        EXPECT_GT(broadband, 0.0);
        EXPECT_LT(std::fabs(20.0 * std::log10(lowBand / highBand)), 1.0);

        // Independent window sets fluctuate; long averaging should be closer to its
        // own short-duration mean only statistically, so compare robust band means.
        const double shortMean = linearMean(shortLtas, first, last);
        EXPECT_LT(std::fabs(20.0 * std::log10(broadband / shortMean)), 1.5);
        for (float value : longLtas) {
            EXPECT_TRUE(std::isfinite(value));
        }

        const double binHz = static_cast<double>(sampleRate) / fftSize;
        EXPECT_NEAR((fftSize / 4) * binHz, sampleRate / 4.0, 1e-9);
    }
}

TEST(FftAnalyzerTest, BoundaryLengthsAndIncompleteTailFollowFullWindowContract) {
    constexpr int n = 2048;
    constexpr int hop = 512;
    dsp::FftAnalyzer analyzer(n, 44100, dsp::FftAnalyzer::WindowType::Hann, hop);
    for (const std::size_t length :
         {std::size_t{0}, std::size_t{1}, static_cast<std::size_t>(n - 1),
          static_cast<std::size_t>(n), static_cast<std::size_t>(n + 1),
          static_cast<std::size_t>(n + hop - 1), static_cast<std::size_t>(n + hop),
          static_cast<std::size_t>(n * 100)}) {
        std::vector<float> input(length, 0.0f);
        const auto result = analyzer.computeLtas(input);
        ASSERT_EQ(result.size(), analyzer.numBins());
        const std::size_t expectedFrames =
            length == 0 ? 0 : (length < n ? 1 : (length - n) / hop + 1);
        EXPECT_EQ(analyzer.spectrogram().size(), expectedFrames);
        for (float bin : result) {
            EXPECT_TRUE(std::isfinite(bin));
            EXPECT_EQ(bin, -120.0f);
        }
    }

    std::vector<float> impulse(n, 0.0f);
    impulse[0] = 1.0f;
    const auto impulseResult = analyzer.computeLtas(impulse);
    EXPECT_TRUE(std::all_of(impulseResult.begin(), impulseResult.end(),
                            [](float value) { return std::isfinite(value); }));
}

TEST(FftAnalyzerTest, BinCenteredSineAndInputLevelScalingAreConsistent) {
    constexpr int n = 4096;
    constexpr int sampleRate = 48000;
    constexpr int bin = 173;
    std::vector<float> input(n);
    for (int i = 0; i < n; ++i) {
        input[static_cast<std::size_t>(i)] =
            0.4f * static_cast<float>(std::sin(2.0 * kPi * bin * i / n));
    }
    dsp::FftAnalyzer analyzer(n, sampleRate);
    const auto reference = analyzer.computeLtas(input);
    const auto axisBin = static_cast<std::size_t>(
        std::distance(reference.begin(), std::max_element(reference.begin(), reference.end())));
    EXPECT_EQ(axisBin, static_cast<std::size_t>(bin));
    EXPECT_NEAR(static_cast<double>(axisBin) * sampleRate / n,
                static_cast<double>(bin) * sampleRate / n, 1e-9);

    for (float &sample : input) {
        sample *= 0.1f;
    }
    const auto reduced = analyzer.computeLtas(input);
    EXPECT_NEAR(reference[static_cast<std::size_t>(bin)] - reduced[static_cast<std::size_t>(bin)],
                20.0f, 0.02f);
    for (float value : reduced) {
        EXPECT_TRUE(std::isfinite(value));
    }
}
