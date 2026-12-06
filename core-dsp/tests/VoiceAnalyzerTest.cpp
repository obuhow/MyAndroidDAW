#include "dsp/VoiceAnalyzer.h"

#include <gtest/gtest.h>

#include <cmath>
#include <vector>

namespace {

// A synthetic "voice": a fundamental plus two formant-like resonances. The LTAS of
// this signal must show the resonances as peaks around 800 Hz and 1600 Hz.
std::vector<float> makeVoice(double sampleRate, double fundamental, std::size_t frames) {
    std::vector<float> out(frames, 0.0f);
    for (std::size_t i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / sampleRate;
        double v = 0.0;
        for (int harmonic = 1; harmonic <= 40; ++harmonic) {
            const double f = fundamental * static_cast<double>(harmonic);
            if (f > sampleRate * 0.45) {
                break;
            }
            double gain = 1.0 / static_cast<double>(harmonic);
            // Formant-like envelope: boosts around 800 Hz and 1600 Hz.
            gain *= 1.0 + 8.0 * std::exp(-std::pow((f - 800.0) / 180.0, 2.0));
            gain *= 1.0 + 6.0 * std::exp(-std::pow((f - 1600.0) / 220.0, 2.0));
            v += gain * std::sin(2.0 * 3.14159265358979 * f * t);
        }
        out[i] = static_cast<float>(v * 0.2);
    }
    return out;
}

bool hasPeakNear(const std::vector<std::pair<float, float>> &formants, double target,
                 double toleranceHz) {
    for (const auto &peak : formants) {
        if (std::abs(static_cast<double>(peak.first) - target) <= toleranceHz) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST(VoiceAnalyzerTest, EmptyInputProducesEmptyAnalysis) {
    dsp::VoiceAnalyzer analyzer(48000.0);
    const dsp::VoiceAnalysis result = analyzer.analyze(nullptr, 0);
    EXPECT_TRUE(result.empty());
    EXPECT_TRUE(result.dynamicBands.empty());
}

TEST(VoiceAnalyzerTest, MeasuresFormantPeaksOfTheRecording) {
    constexpr double sr = 48000.0;
    const std::vector<float> voice = makeVoice(sr, 110.0, 48000);

    dsp::VoiceAnalyzer analyzer(sr);
    const dsp::VoiceAnalysis result = analyzer.analyze(voice);

    EXPECT_FALSE(result.empty());
    EXPECT_TRUE(hasPeakNear(result.formants, 800.0, 120.0));
    EXPECT_TRUE(hasPeakNear(result.formants, 1600.0, 160.0));
}

TEST(VoiceAnalyzerTest, SuggestedBandsFollowTheMeasuredZones) {
    constexpr double sr = 48000.0;
    // A signal with a strong low tone and a strong 7 kHz component.
    std::vector<float> voice(48000, 0.0f);
    for (std::size_t i = 0; i < voice.size(); ++i) {
        const double t = static_cast<double>(i) / sr;
        voice[i] = static_cast<float>(0.5 * std::sin(2.0 * 3.14159265358979 * 200.0 * t) +
                                      0.2 * std::sin(2.0 * 3.14159265358979 * 7500.0 * t));
    }

    dsp::VoiceAnalyzer analyzer(sr);
    const dsp::VoiceAnalysis result = analyzer.analyze(voice);

    EXPECT_TRUE(result.boom);
    EXPECT_TRUE(result.sibilance);
    ASSERT_FALSE(result.dynamicBands.empty());
    // The low zone is proposed first, the de-esser last.
    EXPECT_NEAR(result.dynamicBands.front().frequencyHz, 200.0f, 1.0f);
    EXPECT_NEAR(result.dynamicBands.back().frequencyHz, 7500.0f, 1.0f);
}

TEST(VoiceAnalyzerTest, FormantsProduceUnmaskingSuggestions) {
    constexpr double sr = 48000.0;
    const std::vector<float> voice = makeVoice(sr, 110.0, 48000);

    dsp::VoiceAnalyzer analyzer(sr);
    const dsp::VoiceAnalysis result = analyzer.analyze(voice);

    EXPECT_FALSE(result.staticCarveBands.empty());
    EXPECT_FALSE(result.sidechainBands.empty());
    for (const auto &band : result.sidechainBands) {
        EXPECT_GE(band.frequencyHz, 500.0f);
        EXPECT_LE(band.frequencyHz, 4000.0f);
    }
}
