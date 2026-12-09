#include "dsp/m5/M5FeatureExtractor.h"
#include "dsp/m5/M5Control.h"
#include "dsp/m5/ModulationTimeline.h"

#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

#include <gtest/gtest.h>

using namespace dsp::m5;

static std::vector<float> makeSine(float freq, int sr, int n) {
    std::vector<float> x(n);
    for (int i = 0; i < n; ++i) {
        x[i] = 0.5f * std::sin(2.0f * 3.14159265358979323846f * freq * i / sr);
    }
    return x;
}

static std::vector<float> makeConstant(float v, int n) { return std::vector<float>(n, v); }

TEST(M5FeatureExtractorTest, EmptyInput) {
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, nullptr, 0, nullptr, 0);
    ASSERT_TRUE(tl.valid());
    EXPECT_EQ(tl.frameCount(), 0u);
    EXPECT_EQ(tl.sourceLength(), 0);
}

TEST(M5FeatureExtractorTest, ShorterThanWindow) {
    int n = 2047;
    auto agg = makeConstant(0.1f, n);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, agg.data(), agg.size(), agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    EXPECT_EQ(tl.frameCount(), 0u);
    EXPECT_EQ(tl.sourceLength(), n);
}

TEST(M5FeatureExtractorTest, ExactlyOneWindow) {
    int N = 2048;
    auto agg = makeConstant(0.1f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, agg.data(), agg.size(), agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    EXPECT_EQ(tl.frameCount(), 1u);
    EXPECT_EQ(tl.frame(0).frameIndex, N);
}

TEST(M5FeatureExtractorTest, FrameCountBoundaries) {
    int N = 2048, H = 512;
    {
        int L = N + H - 1;
        auto agg = makeConstant(0.1f, L);
        M5FeatureExtractor ext;
        auto tl = ext.extract(1, agg.data(), agg.size(), agg.data(), agg.size());
        ASSERT_TRUE(tl.valid());
        EXPECT_EQ(tl.frameCount(), 1u);
    }
    {
        int L = N + H;
        auto agg = makeConstant(0.1f, L);
        M5FeatureExtractor ext;
        auto tl = ext.extract(1, agg.data(), agg.size(), agg.data(), agg.size());
        ASSERT_TRUE(tl.valid());
        EXPECT_EQ(tl.frameCount(), 2u);
    }
}

TEST(M5FeatureExtractorTest, ExactZeroSilence) {
    int N = 2048;
    auto agg = makeConstant(0.0f, N);
    auto lead = makeConstant(0.0f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    ASSERT_EQ(tl.frameCount(), 1u);
    const auto &f = tl.frame(0);
    EXPECT_TRUE(f.validFlags & ModulationFrame::ValidEnvelope);
    EXPECT_FLOAT_EQ(f.vocalEnvelope, 0.0f);
    EXPECT_FLOAT_EQ(f.vocalRmsDb, -120.0f);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidPitch);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidSpectral);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidHnr);
}

TEST(M5FeatureExtractorTest, SubthresholdLead) {
    int N = 2048;
    auto agg = makeConstant(0.5f, N);
    std::vector<float> lead(N, 1e-5f);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    const auto &f = tl.frame(0);
    EXPECT_TRUE(f.validFlags & ModulationFrame::ValidEnvelope);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidPitch);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidSpectral);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidHnr);
}

TEST(M5FeatureExtractorTest, AggregateSilenceValidLead) {
    int N = 2048;
    auto agg = makeConstant(0.0f, N);
    auto lead = makeSine(440.0f, 48000, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    const auto &f = tl.frame(0);
    EXPECT_TRUE(f.validFlags & ModulationFrame::ValidEnvelope);
    EXPECT_FLOAT_EQ(f.vocalEnvelope, 0.0f);
    EXPECT_FLOAT_EQ(f.vocalRmsDb, -120.0f);
    // pitch valid because lead rms >= threshold
    EXPECT_TRUE(f.validFlags & ModulationFrame::ValidPitch);
}

TEST(M5FeatureExtractorTest, MissingLeadValidEnvelope) {
    int N = 2048;
    auto agg = makeSine(220.0f, 48000, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, nullptr, 0, agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    const auto &f = tl.frame(0);
    EXPECT_TRUE(f.validFlags & ModulationFrame::ValidEnvelope);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidPitch);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidSpectral);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidHnr);
}

TEST(M5FeatureExtractorTest, NaNInfSanitation) {
    int N = 2048;
    std::vector<float> agg(N, 0.0f);
    agg[0] = std::nanf("");
    agg[1] = std::numeric_limits<float>::infinity();
    agg[2] = -std::numeric_limits<float>::infinity();
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, nullptr, 0, agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    const auto &f = tl.frame(0);
    EXPECT_TRUE(std::isfinite(f.vocalEnvelope));
    EXPECT_TRUE(std::isfinite(f.vocalRmsDb));
}

TEST(M5FeatureExtractorTest, InputUnchanged) {
    int N = 2048;
    auto agg = makeSine(440.0f, 48000, N);
    auto aggCopy = agg;
    auto lead = makeSine(220.0f, 48000, N);
    auto leadCopy = lead;
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    (void)tl;
    EXPECT_EQ(agg, aggCopy);
    EXPECT_EQ(lead, leadCopy);
}

TEST(M5FeatureExtractorTest, InvalidConfig) {
    M5FeatureExtractor::Config cfg;
    cfg.sampleRate = 44100;
    M5FeatureExtractor ext(cfg);
    EXPECT_FALSE(ext.valid());
    auto tl = ext.extract(1, nullptr, 0, nullptr, 0);
    EXPECT_FALSE(tl.valid());
}

TEST(M5FeatureExtractorTest, RmsConstant) {
    int N = 2048;
    auto agg = makeConstant(0.5f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, nullptr, 0, agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    const auto &f = tl.frame(0);
    EXPECT_NEAR(f.vocalEnvelope, 0.5f, 1e-6f);
    EXPECT_NEAR(f.vocalRmsDb, 20.0f * std::log10(0.5f), 1e-4f);
}

TEST(M5FeatureExtractorTest, RmsSine) {
    int N = 2048;
    float freq = 48000.0f * 16.0f / (float)N;
    auto agg = makeSine(freq, 48000, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, nullptr, 0, agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    const auto &f = tl.frame(0);
    float expectedRms = 0.5f / std::sqrt(2.0f);
    EXPECT_NEAR(f.vocalEnvelope, expectedRms, 1e-5f);
    EXPECT_NEAR(f.vocalRmsDb, 20.0f * std::log10(expectedRms), 1e-4f);
}

TEST(M5FeatureExtractorTest, RmsAboveFullScale) {
    int N = 2048;
    auto agg = makeConstant(2.0f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, nullptr, 0, agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    const auto &f = tl.frame(0);
    EXPECT_FLOAT_EQ(f.vocalEnvelope, 1.0f);
    EXPECT_NEAR(f.vocalRmsDb, 20.0f * std::log10(2.0f), 1e-4f);
}

TEST(M5FeatureExtractorTest, MidiCentsA4) {
    int N = 2048 * 4; // ensure frames
    auto lead = makeSine(440.0f, 48000, N);
    auto agg = makeConstant(0.5f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    bool found = false;
    for (std::size_t i = 0; i < tl.frameCount(); ++i) {
        const auto &f = tl.frame(i);
        if (f.validFlags & ModulationFrame::ValidPitch) {
            found = true;
            EXPECT_EQ(f.midiNote, 69);
            EXPECT_NEAR(f.centsDeviation, 0.0f, 1e-3f);
            break;
        }
    }
    EXPECT_TRUE(found);
}

TEST(M5FeatureExtractorTest, DetuningPositiveNegative) {
    int N = 2048 * 4;
    {
        auto lead = makeSine(436.5f, 48000, N);
        auto agg = makeConstant(0.5f, N);
        M5FeatureExtractor ext;
        auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
        bool found = false;
        for (std::size_t i = 0; i < tl.frameCount(); ++i) {
            const auto &f = tl.frame(i);
            if (f.validFlags & ModulationFrame::ValidPitch) {
                found = true;
                EXPECT_EQ(f.midiNote, 69);
                EXPECT_LT(f.centsDeviation, 0.0f);
                break;
            }
        }
        EXPECT_TRUE(found);
    }
    {
        auto lead = makeSine(466.16f, 48000, N);
        auto agg = makeConstant(0.5f, N);
        M5FeatureExtractor ext;
        auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
        bool found = false;
        for (std::size_t i = 0; i < tl.frameCount(); ++i) {
            const auto &f = tl.frame(i);
            if (f.validFlags & ModulationFrame::ValidPitch) {
                found = true;
                EXPECT_EQ(f.midiNote, 70);
                break;
            }
        }
        EXPECT_TRUE(found);
    }
}

TEST(M5FeatureExtractorTest, PitchRepresentativeFrequencies) {
    int N = 2048 * 4;
    for (float fr : {110.0f, 220.0f, 440.0f, 880.0f}) {
        auto lead = makeSine(fr, 48000, N);
        auto agg = makeConstant(0.5f, N);
        M5FeatureExtractor ext;
        auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
        bool found = false;
        for (std::size_t i = 0; i < tl.frameCount(); ++i) {
            const auto &f = tl.frame(i);
            if (f.validFlags & ModulationFrame::ValidPitch) {
                found = true;
                int expectedMidi = (int)std::lround(69.0 + 12.0 * std::log2(fr / 440.0));
                EXPECT_EQ(f.midiNote, expectedMidi);
                // cents error <= 3
                double p = 69.0 + 12.0 * std::log2(fr / 440.0);
                double cents = 100.0 * (p - (double)f.midiNote);
                EXPECT_NEAR(f.centsDeviation, cents, 3.0);
                break;
            }
        }
        EXPECT_TRUE(found);
    }
}

TEST(M5FeatureExtractorTest, SilenceInvalidPitch) {
    int N = 2048;
    auto lead = makeConstant(0.0f, N);
    auto agg = makeConstant(0.5f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    const auto &f = tl.frame(0);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidPitch);
    EXPECT_FALSE(f.voiced);
    EXPECT_FLOAT_EQ(f.freqHz, 0.0f);
    EXPECT_EQ(f.midiNote, -1);
}

TEST(M5FeatureExtractorTest, SpectralCentroidBinSine) {
    int N = 2048;
    int k = 20;
    float freq = (float)k * 48000.0f / (float)N;
    auto lead = makeSine(freq, 48000, N);
    auto agg = makeConstant(0.5f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    const auto &f = tl.frame(0);
    ASSERT_TRUE(f.validFlags & ModulationFrame::ValidSpectral);
    EXPECT_NEAR(f.spectralCentroidHz, freq, 0.1);
}

TEST(M5FeatureExtractorTest, SpectralCentroidTwoTone) {
    int N = 2048;
    int k1 = 20, k2 = 40;
    float f1 = (float)k1 * 48000.0f / (float)N;
    float f2 = (float)k2 * 48000.0f / (float)N;
    std::vector<float> lead(N, 0.0f);
    for (int i = 0; i < N; ++i) {
        lead[i] = 0.25f * std::sin(2.0f * 3.14159265f * f1 * i / 48000.0f) +
                  0.25f * std::sin(2.0f * 3.14159265f * f2 * i / 48000.0f);
    }
    auto agg = makeConstant(0.5f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    const auto &f = tl.frame(0);
    ASSERT_TRUE(f.validFlags & ModulationFrame::ValidSpectral);
    EXPECT_NEAR(f.spectralCentroidHz, (f1 + f2) / 2.0f, 0.5);
}

TEST(M5FeatureExtractorTest, SpectralFlatnessTonal) {
    int N = 2048;
    auto lead = makeSine(440.0f, 48000, N);
    auto agg = makeConstant(0.5f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    const auto &f = tl.frame(0);
    ASSERT_TRUE(f.validFlags & ModulationFrame::ValidSpectral);
    EXPECT_LT(f.spectralFlatness, 0.1);
}

TEST(M5FeatureExtractorTest, SpectralFlatnessNoise) {
    int N = 2048;
    std::mt19937 rng(12345);
    std::uniform_real_distribution<float> dist(-1.0f, 1.0f);
    std::vector<float> lead(N);
    for (int i = 0; i < N; ++i)
        lead[i] = 0.3f * dist(rng);
    auto agg = makeConstant(0.5f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    const auto &f = tl.frame(0);
    ASSERT_TRUE(f.validFlags & ModulationFrame::ValidSpectral);
    EXPECT_GT(f.spectralFlatness, 0.5);
}

TEST(M5FeatureExtractorTest, DcOnlyInvalidSpectral) {
    int N = 2048;
    auto lead = makeConstant(0.5f, N);
    auto agg = makeConstant(0.5f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    const auto &f = tl.frame(0);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidSpectral);
}

TEST(M5FeatureExtractorTest, HnrSineHigh) {
    int N = 2048 * 4;
    auto lead = makeSine(220.0f, 48000, N);
    auto agg = makeConstant(0.5f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    bool found = false;
    for (std::size_t i = 0; i < tl.frameCount(); ++i) {
        const auto &f = tl.frame(i);
        if (f.validFlags & ModulationFrame::ValidHnr) {
            found = true;
            EXPECT_GE(f.hnrDb, 30.0);
            break;
        }
    }
    EXPECT_TRUE(found);
}

TEST(M5FeatureExtractorTest, HnrDecreasesWithNoise) {
    int N = 2048 * 4;
    auto lead1 = makeSine(220.0f, 48000, N);
    std::vector<float> lead2 = lead1;
    std::mt19937 rng(999);
    std::normal_distribution<float> nd(0.0f, 0.1f);
    for (auto &v : lead2)
        v += nd(rng);
    auto agg = makeConstant(0.5f, N);
    M5FeatureExtractor ext;
    auto tl1 = ext.extract(1, lead1.data(), lead1.size(), agg.data(), agg.size());
    auto tl2 = ext.extract(1, lead2.data(), lead2.size(), agg.data(), agg.size());
    double h1 = -100, h2 = -100;
    for (std::size_t i = 0; i < tl1.frameCount(); ++i) {
        if (tl1.frame(i).validFlags & ModulationFrame::ValidHnr) {
            h1 = tl1.frame(i).hnrDb;
            break;
        }
    }
    for (std::size_t i = 0; i < tl2.frameCount(); ++i) {
        if (tl2.frame(i).validFlags & ModulationFrame::ValidHnr) {
            h2 = tl2.frame(i).hnrDb;
            break;
        }
    }
    EXPECT_LT(h2, h1);
}

TEST(M5FeatureExtractorTest, HnrIndependentReference) {
    // Compare production HNR to independent implementation of specified estimator for one frame.
    int N = 2048;
    auto lead = makeSine(220.0f, 48000, N);
    auto agg = makeConstant(0.5f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    const auto &f = tl.frame(0);
    ASSERT_TRUE(f.validFlags & ModulationFrame::ValidHnr);
    // independent calc
    double mean = 0.0;
    for (int i = 0; i < N; ++i)
        mean += lead[i];
    mean /= N;
    std::vector<double> y(N);
    for (int i = 0; i < N; ++i)
        y[i] = lead[i] - mean;
    double f0 = f.freqHz;
    double tau = 48000.0 / f0;
    int l = (int)std::floor(tau);
    double alpha = tau - l;
    auto rhoAt = [&](int j) -> double {
        double s0 = 0, s1 = 0, s2 = 0;
        int cnt = N - j;
        for (int n = 0; n < cnt; ++n) {
            double a = y[n], b = y[n + j];
            s0 += a * b;
            s1 += a * a;
            s2 += b * b;
        }
        return s0 / std::sqrt(s1 * s2);
    };
    double r = (1 - alpha) * rhoAt(l) + alpha * rhoAt(l + 1);
    double rSafe = std::clamp(r, 1e-6, 1 - 1e-6);
    double hnr = 10.0 * std::log10(rSafe / (1 - rSafe));
    hnr = std::clamp(hnr, -60.0, 60.0);
    EXPECT_NEAR(f.hnrDb, (float)hnr, 1e-3f);
}

TEST(M5FeatureExtractorTest, HnrInvalidWhenPitchInvalid) {
    int N = 2048;
    auto lead = makeConstant(0.0f, N);
    auto agg = makeConstant(0.5f, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    const auto &f = tl.frame(0);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidHnr);
}

TEST(M5FeatureExtractorTest, FinitePathological) {
    int N = 2048;
    std::vector<float> lead(N);
    for (int i = 0; i < N; ++i)
        lead[i] = (i % 2 == 0) ? 1e-12f : -1e-12f;
    auto agg = lead;
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    ASSERT_TRUE(tl.valid());
    const auto &f = tl.frame(0);
    EXPECT_TRUE(std::isfinite(f.vocalEnvelope));
    EXPECT_TRUE(std::isfinite(f.vocalRmsDb));
    EXPECT_TRUE(std::isfinite(f.spectralCentroidHz));
    EXPECT_TRUE(std::isfinite(f.spectralFlatness));
    EXPECT_TRUE(std::isfinite(f.hnrDb));
}

TEST(M5FeatureExtractorTest, FutureFieldsInvalid) {
    int N = 2048;
    auto lead = makeSine(440.0f, 48000, N);
    auto agg = makeSine(440.0f, 48000, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, lead.data(), lead.size(), agg.data(), agg.size());
    const auto &f = tl.frame(0);
    EXPECT_EQ(f.vibratoRateHz, 0.0f);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidVibrato);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidActiveNotes);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidBass);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidTempo);
    EXPECT_FALSE(f.validFlags & ModulationFrame::ValidKey);
    EXPECT_EQ(f.activeNoteCount, 0u);
    EXPECT_EQ(f.bassMidiNote, -1);
    EXPECT_EQ(f.keyRoot, 0u);
    EXPECT_EQ(f.scale, Scale::Unknown);
}

TEST(M5FeatureExtractorTest, OneStreamOverload) {
    int N = 2048;
    auto pcm = makeSine(440.0f, 48000, N);
    M5FeatureExtractor ext;
    auto tl = ext.extract(1, pcm.data(), pcm.size());
    ASSERT_TRUE(tl.valid());
    EXPECT_EQ(tl.frameCount(), 1u);
}