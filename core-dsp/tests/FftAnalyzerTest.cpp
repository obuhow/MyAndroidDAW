#include "dsp/FftAnalyzer.h"

#include <cmath>
#include <cstddef>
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
