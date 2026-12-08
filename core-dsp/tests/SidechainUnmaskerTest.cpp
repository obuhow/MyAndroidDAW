#include "dsp/SidechainUnmasker.h"
#include "dsp/BiquadFilter.h"
#include "dsp/FftAnalyzer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <gtest/gtest.h>
#include <iostream>
#include <numbers>
#include <numeric>
#include <vector>

using namespace dsp;

namespace {

float maxPcmError(const float *a, const float *b, std::size_t samples) {
    float error = 0.0f;
    for (std::size_t i = 0; i < samples; ++i) {
        error = std::max(error, std::abs(a[i] - b[i]));
    }
    return error;
}

} // namespace

TEST(SidechainUnmaskerTest, StaticCarveReconfiguresAfterSampleRateChange) {
    constexpr std::size_t frames = 4096;
    const StaticCarveBand band{2000, -9, 2, true};
    double oldRate = 48000;
    for (const double rate : {96000.0, 44100.0}) {
        SidechainUnmasker reused;
        reused.prepare(oldRate);
        reused.setMode(UnmaskingMode::StaticCarve);
        reused.updateStaticBands(&band, 1);
        std::array<float, frames> warm{};
        for (std::size_t i = 0; i < frames; ++i) {
            warm[i] = static_cast<float>(
                0.5 * std::sin(2 * std::numbers::pi * band.frequencyHz * i / oldRate));
        }
        reused.processMonoInPlace(nullptr, warm.data(), warm.size());
        reused.prepare(rate);
        reused.updateStaticBands(&band, 1);

        SidechainUnmasker fresh;
        fresh.prepare(rate);
        fresh.setMode(UnmaskingMode::StaticCarve);
        fresh.updateStaticBands(&band, 1);
        for (const int frequency : {1400, 1700, 2000, 2400, 2900}) {
            SCOPED_TRACE(::testing::Message() << oldRate << " -> " << rate << ", " << frequency);
            std::array<float, frames> input{};
            for (std::size_t i = 0; i < frames; ++i) {
                input[i] =
                    static_cast<float>(0.5 * std::sin(2 * std::numbers::pi * frequency * i / rate));
            }
            auto actual = input;
            auto expected = input;
            reused.processMonoInPlace(nullptr, actual.data(), frames);
            fresh.processMonoInPlace(nullptr, expected.data(), frames);
            const auto power = [](const auto &samples) {
                const auto start = samples.begin() + frames / 2;
                return std::inner_product(start, samples.end(), start, 0.0);
            };
            const double actualDb = 10 * std::log10(power(actual) / power(input));
            const double expectedDb = 10 * std::log10(power(expected) / power(input));
            const float pcmError = maxPcmError(actual.data(), expected.data(), frames);
            std::cout << oldRate << " -> " << rate << ", " << frequency << " Hz: response "
                      << actualDb << " vs " << expectedDb << " dB, maxAbsError PCM " << pcmError
                      << '\n';
            EXPECT_LE(pcmError, 2e-6f);
            EXPECT_NEAR(actualDb, expectedDb, 1e-4);
        }
        oldRate = rate;
    }
}

TEST(SidechainUnmaskerTest, SidechainDetectorTimeConstantsFollowNewSampleRate) {
    constexpr int rate = 96000;
    constexpr int onsetFrames = rate / 20;
    constexpr int releaseFrames = rate / 10;
    const SidechainBandConfig band{2000, 2, -30, 4, 5, 20, -9};
    SidechainUnmasker reused, fresh;
    const auto applyPreset = [&](SidechainUnmasker &unmasker) {
        unmasker.setMode(UnmaskingMode::SidechainDynamic);
        unmasker.updateSidechainBands(&band, 1);
    };
    reused.prepare(48000);
    applyPreset(reused);
    reused.prepare(rate);
    applyPreset(reused);
    fresh.prepare(rate);
    applyPreset(fresh);

    std::array<int, 2> attack{}, release{};
    std::array<float, 2> releaseStart{};
    float envelopeError = 0;
    float pcmError = 0;
    for (int i = 0; i < onsetFrames + releaseFrames; ++i) {
        const float key = i < onsetFrames ? 0.5f : 0.0f;
        const float input =
            static_cast<float>(0.5 * std::sin(2 * std::numbers::pi * 2000 * i / rate));
        std::array<float, 2> pcm{input, input};
        std::array<float, 2> envelope{};
        const std::array paths{&reused, &fresh};
        for (std::size_t j = 0; j < paths.size(); ++j) {
            paths[j]->processMonoInPlace(&key, &pcm[j], 1);
            envelope[j] = std::pow(10.0f, paths[j]->lastBandDetectorDb(0) / 20.0f);
            if (i < onsetFrames && attack[j] == 0 && envelope[j] >= key * (1 - std::exp(-1.0))) {
                attack[j] = i + 1;
            }
            if (i == onsetFrames - 1) {
                releaseStart[j] = envelope[j];
            }
            if (i >= onsetFrames && release[j] == 0 &&
                envelope[j] <= releaseStart[j] * std::exp(-1.0)) {
                release[j] = i - onsetFrames + 1;
            }
        }
        envelopeError = std::max(envelopeError, std::abs(envelope[0] - envelope[1]));
        pcmError = std::max(pcmError, std::abs(pcm[0] - pcm[1]));
    }
    const auto milliseconds = [](int frames) { return frames * 1000.0 / rate; };
    std::cout << "Attack " << milliseconds(attack[0]) << " vs " << milliseconds(attack[1])
              << " ms, release " << milliseconds(release[0]) << " vs " << milliseconds(release[1])
              << " ms, max envelope error " << envelopeError << ", maxAbsError PCM " << pcmError
              << '\n';
    EXPECT_NEAR(milliseconds(attack[0]), band.attackMs, milliseconds(2));
    EXPECT_NEAR(milliseconds(release[0]), band.releaseMs, milliseconds(2));
    EXPECT_LE(envelopeError, 2e-6f);
    EXPECT_LE(pcmError, 2e-6f);
}

TEST(SidechainUnmaskerTest, StaticCarvePreservesFilterHistoryOnGainChange) {
    constexpr std::size_t frames = 256;
    SidechainUnmasker unmasker;
    unmasker.prepare(48000);
    unmasker.setMode(UnmaskingMode::StaticCarve);
    StaticCarveBand band{900, -2, 2, true};
    unmasker.updateStaticBands(&band, 1);
    BiquadFilter reference;
    reference.configure(BiquadType::Peaking, 48000, 900, 2, -2);

    std::size_t frame = 0;
    const auto compareBlock = [&] {
        std::array<float, 2 * frames> actual{};
        for (std::size_t i = 0; i < frames; ++i, ++frame) {
            actual[2 * i] =
                static_cast<float>(0.5 * std::sin(2 * std::numbers::pi * 900 * frame / 48000));
            actual[2 * i + 1] = -0.5f * actual[2 * i];
        }
        auto expected = actual;
        reference.processStereoInPlace(expected.data(), frames);
        unmasker.processStereoInPlace(nullptr, actual.data(), frames);
        double squaredError = 0;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            const double error = actual[i] - expected[i];
            squaredError += error * error;
        }
        return std::array<double, 4>{actual[0], expected[0],
                                     maxPcmError(actual.data(), expected.data(), actual.size()),
                                     std::sqrt(squaredError / actual.size())};
    };
    for (int block = 0; block < 12; ++block) {
        EXPECT_LE(compareBlock()[2], 2e-6);
    }
    int step = 0;
    for (const float gain : {-4.0f, -6.0f, -4.0f, -2.0f}) {
        SCOPED_TRACE(gain);
        band.gainDb = gain;
        unmasker.updateStaticBands(&band, 1);
        reference.configure(BiquadType::Peaking, 48000, 900, 2, gain);
        const auto [actual, expected, peak, rms] = compareBlock();
        const auto key = "step" + std::to_string(++step);
        RecordProperty(key + "_first", std::to_string(actual) + "/" + std::to_string(expected));
        RecordProperty(key + "_peak", std::to_string(peak));
        RecordProperty(key + "_rms", std::to_string(rms));
        EXPECT_LE(peak, 2e-6) << "First PCM: " << actual << " vs " << expected << ", RMS: " << rms;
    }
}

class SidechainZeroIntensityIsTransparent : public ::testing::TestWithParam<UnmaskingMode> {};

TEST_P(SidechainZeroIntensityIsTransparent, WarmedFiltersMatchDryAtZero) {
    const bool dynamic = GetParam() == UnmaskingMode::SidechainDynamic;
    for (const std::size_t phase : {0u, 1u, 15u}) {
        SCOPED_TRACE(phase);
        SidechainBandConfig side{1000, 2, -20, 4, 0.5f, 5, -12};
        StaticCarveBand carve{1000, -4, 2, true};
        SidechainUnmasker effect, continuous;
        for (auto *processor : {&effect, &continuous}) {
            processor->prepare(48000);
            processor->setMode(GetParam());
            processor->setSidechainBands(&side, 1);
            processor->setStaticBands(&carve, 1);
        }
        std::size_t position = 0;
        const auto run = [&](std::size_t frames, float level, bool silence, bool expectDry) {
            std::vector<float> dry(frames * 2), key(frames * 2, level);
            if (!silence) {
                for (std::size_t i = 0; i < frames; ++i) {
                    const double angle = 2 * std::numbers::pi * (position + i) / 48;
                    dry[2 * i] = static_cast<float>(0.4 * std::sin(angle));
                    dry[2 * i + 1] = static_cast<float>(0.2 * std::cos(angle));
                }
            }
            position += frames;
            auto wet = dry;
            auto reference = dry;
            effect.processStereoInPlace(key.data(), wet.data(), frames);
            continuous.processStereoInPlace(key.data(), reference.data(), frames);
            if (dynamic) {
                EXPECT_EQ(effect.lastBandDetectorDb(0), continuous.lastBandDetectorDb(0));
            }
            const float error = maxPcmError(wet.data(), dry.data(), dry.size());
            if (expectDry) {
                RecordProperty("pcm_error_" + std::to_string(phase) + "_" + std::to_string(frames),
                               std::to_string(error));
                RecordProperty("applied_" + std::to_string(phase) + "_" + std::to_string(frames),
                               std::to_string(effect.lastBandAppliedGainDb(0)));
                EXPECT_EQ(effect.lastBandAppliedGainDb(0), 0);
                EXPECT_EQ(error, 0);
            }
            return error;
        };
        // A small nonzero cut detects a stale applied gain below the early-update threshold.
        EXPECT_GT(run(4800 + phase, 0.1005f, false, false), 0);
        ASSERT_LT(effect.lastBandAppliedGainDb(0), 0);
        RecordProperty("warm_gain_" + std::to_string(phase),
                       std::to_string(effect.lastBandAppliedGainDb(0)));
        const float warmDetector = effect.lastBandDetectorDb(0);
        side.reductionScale = 0;
        carve.gainDb = 0;
        effect.updateSidechainBands(&side, 1);
        effect.updateStaticBands(&carve, 1);
        run(1, 0.1005f, true, true);
        run(15, 0.5f, false, true);
        run(16, 0.5f, false, true);
        run(256, 0.5f, true, true);
        if (dynamic) {
            EXPECT_GT(effect.lastBandDetectorDb(0), warmDetector);
            RecordProperty("zero_detector", std::to_string(effect.lastBandDetectorDb(0)));
        }
        side.reductionScale = 1;
        carve.gainDb = -4;
        effect.updateSidechainBands(&side, 1);
        effect.updateStaticBands(&carve, 1);
        run(1, 0.5f, false, false);
        EXPECT_LT(effect.lastBandAppliedGainDb(0), -1);
        RecordProperty("resume_gain", std::to_string(effect.lastBandAppliedGainDb(0)));
    }
}

INSTANTIATE_TEST_SUITE_P(StyleModes, SidechainZeroIntensityIsTransparent,
                         ::testing::Values(UnmaskingMode::SidechainDynamic,
                                           UnmaskingMode::StaticCarve),
                         [](const auto &info) {
                             return info.param == UnmaskingMode::SidechainDynamic
                                        ? "SidechainDynamic"
                                        : "StaticCarve";
                         });

TEST(SidechainUnmaskerTest, SidechainDoesNotReactBeforeKeyOnset) {
    constexpr std::size_t frames = 4096, onset = 2048;
    const SidechainBandConfig band{1000, 2, -20, 4, 2, 50, -12};
    std::vector<float> dry(frames), key(frames), silence(frames);
    for (std::size_t i = 0; i < frames; ++i) {
        dry[i] = 0.1f * std::cos(2 * std::numbers::pi_v<float> * i / 48);
        key[i] = i < onset ? 0.0f : 0.5f;
    }
    const auto render = [&](const std::vector<float> &vocal, std::size_t blockSize) {
        SidechainUnmasker effect;
        effect.prepare(48000);
        effect.setMode(UnmaskingMode::SidechainDynamic);
        effect.setSidechainBands(&band, 1);
        auto pcm = dry;
        for (std::size_t offset = 0; offset < frames; offset += blockSize) {
            effect.processMonoInPlace(vocal.data() + offset, pcm.data() + offset, blockSize);
        }
        return pcm;
    };
    const auto whole = render(key, frames);
    const auto split = render(key, onset);
    const auto control = render(silence, frames);
    const float pre = maxPcmError(whole.data(), control.data(), onset);
    const float post = maxPcmError(whole.data() + onset, control.data() + onset, frames - onset);
    const float partitionError = maxPcmError(whole.data(), split.data(), frames);
    std::cout << "First sample (whole/split/control): " << whole[0] << '/' << split[0] << '/'
              << control[0] << "; key vs control pre/post=" << pre << '/' << post
              << "; whole vs split=" << partitionError << '\n';
    EXPECT_EQ(pre, 0.0f);
    EXPECT_LE(partitionError, 2e-6f);
    EXPECT_EQ(whole[onset], control[onset]);
    EXPECT_GT(post, 0.01f);
    const auto energy = [](const auto &pcm) {
        return std::inner_product(pcm.end() - 480, pcm.end(), pcm.end() - 480, 0.0);
    };
    EXPECT_LT(energy(whole), 0.6 * energy(control));
}

TEST(SidechainUnmaskerTest, SidechainProcessingIsBlockSizeIndependent) {
    constexpr std::size_t frames = 12357;
    const std::array<SidechainBandConfig, 2> bands{
        {{720, 2, -24, 4, 2, 8, -10}, {1240, 3, -22, 3, 4, 12, -9}}};
    using Telemetry = std::array<float, 6>;
    std::vector<Telemetry> monoReference;
    for (const std::size_t channels : {1, 2}) {
        std::vector<float> key(frames * channels), dry(frames * channels);
        for (std::size_t i = 0; i < frames; ++i) {
            const float level = (i / 2203) % 2 ? 0.5f : 0.0f;
            key[i * channels] = level;
            dry[i * channels] = 0.1f * std::cos(0.094f * i);
            if (channels == 2) {
                key[2 * i] *= 0.25f;
                key[2 * i + 1] = -level;
                dry[2 * i + 1] = 0.2f * std::sin(0.163f * i);
            }
        }
        const auto render = [&](std::size_t blockSize, std::vector<Telemetry> &telemetry) {
            SidechainUnmasker effect;
            effect.prepare(48000);
            effect.setMode(UnmaskingMode::SidechainDynamic);
            effect.setSidechainBands(bands.data(), bands.size());
            auto pcm = dry;
            for (std::size_t offset = 0; offset < frames; offset += blockSize) {
                const std::size_t count = std::min(blockSize, frames - offset);
                const auto *input = key.data() + offset * channels;
                auto *output = pcm.data() + offset * channels;
                if (channels == 1) {
                    effect.processMonoInPlace(input, output, count);
                } else {
                    effect.processStereoInPlace(input, output, count);
                }
                Telemetry state{};
                for (std::size_t b = 0; b < bands.size(); ++b) {
                    state[3 * b] = effect.lastBandDetectorDb(b);
                    state[3 * b + 1] = effect.lastBandReductionDb(b);
                    state[3 * b + 2] = effect.lastBandAppliedGainDb(b);
                }
                telemetry[offset + count - 1] = state;
            }
            return pcm;
        };
        std::vector<Telemetry> reference(frames);
        const auto expected = render(1, reference);
        if (channels == 1) {
            monoReference = reference;
        } else {
            EXPECT_EQ(reference, monoReference);
        }
        for (std::size_t i = 0; i < frames; ++i) {
            for (std::size_t b = 0; b < bands.size(); ++b) {
                const float reduction = reference[i][3 * b + 1];
                const float previous = i == 0 ? 0.0f : reference[i - 1][3 * b + 2];
                const auto applied =
                    i % 16 == 0 || std::abs(reduction - previous) >= 0.05f ? reduction : previous;
                ASSERT_EQ(reference[i][3 * b + 2], applied) << "frame " << i << ", band " << b;
            }
        }
        for (const std::size_t blockSize : {128, 191, 256, 1024, 4096}) {
            SCOPED_TRACE(::testing::Message() << channels << " channels, block=" << blockSize);
            std::vector<Telemetry> actual(frames);
            const auto pcm = render(blockSize, actual);
            const float error = maxPcmError(expected.data(), pcm.data(), pcm.size());
            std::cout << channels << " channels, block=" << blockSize << ", PCM error=" << error
                      << '\n';
            EXPECT_LE(error, 2e-6f);
            for (std::size_t end = 0; end < frames;) {
                end += std::min(blockSize, frames - end);
                EXPECT_EQ(actual[end - 1], reference[end - 1]) << "frame " << end - 1;
            }
        }
    }
}

TEST(SidechainUnmaskerTest, LegacyBandAggregateInitializationPreservesIsActive) {
    const SidechainBandConfig band{1000.0f, 2.0f, -40.0f, 4.0f, 2.0f, 50.0f, -9.0f, false};
    EXPECT_FALSE(band.isActive);
    EXPECT_FLOAT_EQ(band.reductionScale, 1.0f);

    constexpr double sampleRate = 48000.0;
    constexpr double pi = 3.14159265358979323846;
    constexpr std::size_t frames = 480;
    SidechainUnmasker unmasker;
    unmasker.prepare(sampleRate);
    unmasker.setMode(UnmaskingMode::SidechainDynamic);
    unmasker.setSidechainBands(&band, 1);
    std::array<float, frames> dry{};
    for (std::size_t i = 0; i < frames; ++i) {
        dry[i] = static_cast<float>(0.5 * std::sin(2.0 * pi * band.frequencyHz * i / sampleRate));
    }
    auto wet = dry;
    unmasker.processMonoInPlace(dry.data(), wet.data(), frames);
    EXPECT_EQ(wet, dry);
    EXPECT_EQ(unmasker.lastBandAppliedGainDb(0), 0.0f);
    EXPECT_TRUE(std::isnan(unmasker.lastBandDetectorDb(0)));
}

TEST(SidechainUnmaskerTest, SidechainInitializesDefaultBand) {
    constexpr double sampleRate = 48000.0;
    constexpr double pi = 3.14159265358979323846;
    constexpr std::size_t frames = 256;
    for (float scale : {0.5f, 1.0f}) {
        SidechainUnmasker um;
        um.prepare(sampleRate);
        um.setMode(UnmaskingMode::SidechainDynamic);
        std::array<SidechainBandConfig, 2> bands{};
        if (scale != 1.0f) {
            bands[0].reductionScale = scale;
        }

        std::array<float, frames> vocal{}, keys{}, output{};
        std::size_t frame = 0;
        const auto processBlock = [&](std::size_t bandCount) {
            for (std::size_t i = 0; i < frames; ++i, ++frame) {
                const double phase = 2.0 * pi * bands[0].frequencyHz * frame / sampleRate;
                vocal[i] = static_cast<float>(std::pow(10.0, -6.0 / 20.0) * std::sin(phase));
                keys[i] = static_cast<float>(0.25 * std::cos(phase));
            }
            output = keys;
            um.updateSidechainBands(bands.data(), bandCount);
            um.processMonoInPlace(vocal.data(), output.data(), frames);
        };
        for (std::size_t block = 0; block < 96; ++block) {
            processBlock(1);
        }

        const float detector = um.lastBandDetectorDb(0);
        const float gain = um.lastBandAppliedGainDb(0);
        const double inputEnergy = std::inner_product(keys.begin(), keys.end(), keys.begin(), 0.0);
        const double outputEnergy =
            std::inner_product(output.begin(), output.end(), output.begin(), 0.0);
        const double pcmGain = 10.0 * std::log10(outputEnergy / inputEnergy);
        const auto metrics = (::testing::Message() << "scale=" << scale << " detector=" << detector
                                                   << " gain=" << gain << " PCM gain=" << pcmGain)
                                 .GetString();
        SCOPED_TRACE(metrics);
        RecordProperty(scale == 0.5f ? "half_scale" : "full_scale", metrics);
        EXPECT_GT(detector, bands[0].thresholdDb + 8.0f);
        const auto expectedGain = [&](float level, float reductionScale) {
            const float raw = (level - bands[0].thresholdDb) * (1.0f / bands[0].ratio - 1.0f);
            const float nominal = std::clamp(raw, bands[0].maxReductionDb, 0.0f);
            return std::max(bands[0].maxReductionDb, nominal * reductionScale);
        };
        EXPECT_NEAR(gain, expectedGain(detector, scale), 0.05f);
        EXPECT_NEAR(pcmGain, gain, 0.15);

        bands[0].reductionScale = scale == 0.5f ? 1.0f : 0.5f;
        um.updateSidechainBands(bands.data(), 1);
        EXPECT_EQ(um.lastBandDetectorDb(0), detector);
        EXPECT_EQ(um.lastBandAppliedGainDb(0), gain);
        processBlock(1);
        EXPECT_NEAR(um.lastBandDetectorDb(0), detector, 0.15f);
        EXPECT_NEAR(um.lastBandAppliedGainDb(0),
                    expectedGain(um.lastBandDetectorDb(0), bands[0].reductionScale), 0.05f);

        um.updateSidechainBands(bands.data(), 2);
        EXPECT_TRUE(std::isnan(um.lastBandDetectorDb(1)));
        processBlock(2);
        EXPECT_GT(um.lastBandDetectorDb(1), -30.0f);
        EXPECT_NEAR(um.lastBandDetectorDb(0), detector, 0.15f);
        for (std::size_t block = 0; block < 96; ++block) {
            processBlock(2);
        }
        EXPECT_NEAR(um.lastBandAppliedGainDb(1), expectedGain(um.lastBandDetectorDb(1), 1.0f),
                    0.05f);
        EXPECT_LT(um.lastBandAppliedGainDb(1), -5.0f);

        for (std::size_t disabledCount : {1u, 2u}) {
            bands[1].isActive = false;
            um.updateSidechainBands(bands.data(), disabledCount);
            EXPECT_TRUE(std::isnan(um.lastBandDetectorDb(1)));
            bands[1].isActive = true;
            um.updateSidechainBands(bands.data(), 2);
            EXPECT_TRUE(std::isnan(um.lastBandDetectorDb(1)));
            EXPECT_EQ(um.lastBandAppliedGainDb(1), 0.0f);
            processBlock(2);
            EXPECT_GT(um.lastBandDetectorDb(1), -30.0f);
            EXPECT_LT(um.lastBandDetectorDb(1), detector - 3.0f);
            for (std::size_t block = 0; block < 96; ++block) {
                processBlock(2);
            }
        }
    }
}

TEST(SidechainUnmaskerTest, BuildStaticCarveFromFormants) {
    FftAnalyzer::ProblemZones zones;
    zones.formantPeaks = {{750.0f, -10.0f}, {1300.0f, -12.0f}, {2600.0f, -15.0f}};
    auto bands = buildStaticCarveFromFormants(zones);
    EXPECT_EQ(bands.size(), 3u);
    for (const auto &b : bands) {
        EXPECT_GE(b.frequencyHz, 200.0f);
        EXPECT_LE(b.frequencyHz, 8000.0f);
    }
    // within ±50 Hz of reference
    EXPECT_NEAR(bands[0].frequencyHz, 750.0f, 50.0f);
    EXPECT_NEAR(bands[1].frequencyHz, 1300.0f, 50.0f);
    EXPECT_NEAR(bands[2].frequencyHz, 2600.0f, 50.0f);
}

TEST(SidechainUnmaskerTest, BuildStaticCarveEmpty) {
    FftAnalyzer::ProblemZones zones;
    auto bands = buildStaticCarveFromFormants(zones);
    EXPECT_TRUE(bands.empty());
}

TEST(SidechainUnmaskerTest, StaticCarveAttenuatesTargetFrequency) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<StaticCarveBand> bands;
    StaticCarveBand b;
    b.frequencyHz = 1000.0f;
    b.gainDb = -3.0f;
    b.q = 3.0f;
    b.isActive = true;
    bands.push_back(b);
    um.setStaticBands(bands);
    um.setMode(UnmaskingMode::StaticCarve);

    const std::size_t N = 4096;
    std::vector<float> synth(2 * N, 0.0f);
    // sine at 1000 Hz
    for (std::size_t i = 0; i < N; ++i) {
        float s = std::sin(2.0f * 3.14159265f * 1000.0f * (float)i / 48000.0f);
        synth[2 * i] = s;
        synth[2 * i + 1] = s;
    }
    std::vector<float> orig = synth;
    um.processStereoInPlace(nullptr, synth.data(), N);

    // compute RMS
    double rmsOrig = 0.0, rmsProc = 0.0;
    for (std::size_t i = 0; i < N; ++i) {
        rmsOrig += orig[2 * i] * orig[2 * i];
        rmsProc += synth[2 * i] * synth[2 * i];
    }
    rmsOrig = std::sqrt(rmsOrig / N);
    rmsProc = std::sqrt(rmsProc / N);
    // attenuation ~ -3 dB => factor ~0.708
    float ratioDb = 20.0f * std::log10((float)(rmsProc / rmsOrig));
    EXPECT_NEAR(ratioDb, -3.0f, 0.5f);
}

TEST(SidechainUnmaskerTest, VocalKeyUnchanged) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<SidechainBandConfig> bands;
    SidechainBandConfig c;
    c.frequencyHz = 1000.0f;
    c.isActive = true;
    bands.push_back(c);
    um.setSidechainBands(bands);
    um.setMode(UnmaskingMode::SidechainDynamic);

    const std::size_t N = 256;
    std::vector<float> vocal(2 * N);
    std::vector<float> synth(2 * N, 0.5f);
    for (std::size_t i = 0; i < N; ++i) {
        vocal[2 * i] = 0.8f * std::sin(2.0f * 3.14159265f * 1000.0f * (float)i / 48000.0f);
        vocal[2 * i + 1] = vocal[2 * i];
    }
    std::vector<float> vocalCopy = vocal;
    um.processStereoInPlace(vocal.data(), synth.data(), N);
    for (std::size_t i = 0; i < 2 * N; ++i) {
        EXPECT_FLOAT_EQ(vocal[i], vocalCopy[i]);
    }
}

TEST(SidechainUnmaskerTest, SidechainReductionWhenLoud) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<SidechainBandConfig> bands;
    SidechainBandConfig c;
    c.frequencyHz = 1000.0f;
    c.thresholdDb = -30.0f;
    c.ratio = 3.0f;
    c.maxReductionDb = -6.0f;
    c.isActive = true;
    bands.push_back(c);
    um.setSidechainBands(bands);
    um.setMode(UnmaskingMode::SidechainDynamic);

    const std::size_t N = 512;
    std::vector<float> vocal(2 * N);
    std::vector<float> synth(2 * N, 0.3f);
    for (std::size_t i = 0; i < N; ++i) {
        vocal[2 * i] = 0.9f;
        vocal[2 * i + 1] = 0.9f;
    }
    um.processStereoInPlace(vocal.data(), synth.data(), N);
    EXPECT_LT(um.lastBandReductionDb(0), -1.0f);
    // not deeper than max
    EXPECT_GE(um.lastBandReductionDb(0), -6.0f - 1e-4f);
}

TEST(SidechainUnmaskerTest, SidechainReturnsToZeroWhenSilent) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<SidechainBandConfig> bands;
    SidechainBandConfig c;
    c.frequencyHz = 1000.0f;
    c.thresholdDb = -30.0f;
    c.ratio = 3.0f;
    c.maxReductionDb = -6.0f;
    c.isActive = true;
    bands.push_back(c);
    um.setSidechainBands(bands);
    um.setMode(UnmaskingMode::SidechainDynamic);

    const std::size_t N = 256;
    std::vector<float> vocal(2 * N, 0.0f);
    std::vector<float> synth(2 * N, 0.3f);
    um.processStereoInPlace(vocal.data(), synth.data(), N);
    EXPECT_FLOAT_EQ(um.lastBandReductionDb(0), 0.0f);
}

TEST(SidechainUnmaskerTest, OffBitExactPassthrough) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    const std::size_t N = 128;
    std::vector<float> synth(2 * N);
    for (std::size_t i = 0; i < 2 * N; ++i) {
        synth[i] = 0.25f * (float)(i % 7) - 0.5f;
    }
    std::vector<float> copy = synth;
    um.processStereoInPlace(nullptr, synth.data(), N);
    for (std::size_t i = 0; i < 2 * N; ++i) {
        EXPECT_FLOAT_EQ(synth[i], copy[i]);
    }
    EXPECT_FLOAT_EQ(um.lastBandReductionDb(0), 0.0f);
}

TEST(SidechainUnmaskerTest, MonoPath) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<SidechainBandConfig> bands;
    SidechainBandConfig c;
    c.frequencyHz = 1000.0f;
    c.thresholdDb = -30.0f;
    c.isActive = true;
    bands.push_back(c);
    um.setSidechainBands(bands);
    um.setMode(UnmaskingMode::SidechainDynamic);

    const std::size_t N = 256;
    std::vector<float> vocal(N, 0.9f);
    std::vector<float> synth(N, 0.3f);
    um.processMonoInPlace(vocal.data(), synth.data(), N);
    EXPECT_LT(um.lastBandReductionDb(0), 0.0f);
    // silent: envelope decays; process enough frames to release
    std::vector<float> vocal2(N, 0.0f);
    std::vector<float> synth2(N, 0.3f);
    for (int k = 0; k < 200; ++k) {
        um.processMonoInPlace(vocal2.data(), synth2.data(), N);
    }
    EXPECT_FLOAT_EQ(um.lastBandReductionDb(0), 0.0f);
}

TEST(SidechainUnmaskerTest, ModeSwitchNoNan) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<SidechainBandConfig> bands;
    SidechainBandConfig c;
    c.frequencyHz = 1000.0f;
    c.isActive = true;
    bands.push_back(c);
    um.setSidechainBands(bands);
    const std::size_t N = 64;
    std::vector<float> synth(2 * N, 0.1f);
    um.setMode(UnmaskingMode::Off);
    um.processStereoInPlace(nullptr, synth.data(), N);
    um.setMode(UnmaskingMode::StaticCarve);
    um.processStereoInPlace(nullptr, synth.data(), N);
    um.setMode(UnmaskingMode::SidechainDynamic);
    std::vector<float> vocal(2 * N, 0.5f);
    um.processStereoInPlace(vocal.data(), synth.data(), N);
    for (std::size_t i = 0; i < 2 * N; ++i) {
        EXPECT_TRUE(std::isfinite(synth[i]));
    }
}

TEST(SidechainUnmaskerTest, LongSilenceNoDenormals) {
    SidechainUnmasker um;
    um.prepare(48000.0);
    std::vector<SidechainBandConfig> bands;
    SidechainBandConfig c;
    c.frequencyHz = 1000.0f;
    c.isActive = true;
    bands.push_back(c);
    um.setSidechainBands(bands);
    um.setMode(UnmaskingMode::SidechainDynamic);
    const std::size_t N = 1024;
    std::vector<float> vocal(2 * N, 0.0f);
    std::vector<float> synth(2 * N, 0.0f);
    for (int k = 0; k < 10; ++k) {
        um.processStereoInPlace(vocal.data(), synth.data(), N);
    }
    for (std::size_t i = 0; i < 2 * N; ++i) {
        EXPECT_TRUE(std::isfinite(synth[i]));
        EXPECT_TRUE(std::fabs(synth[i]) == 0.0f || std::fabs(synth[i]) >= 1e-20f);
    }
}

TEST(SidechainUnmaskerTest, TimingFastAttackSlower) {
    // fast attack should reduce more on first block than slow
    SidechainUnmasker fast, slow;
    fast.prepare(48000.0);
    slow.prepare(48000.0);
    std::vector<SidechainBandConfig> bf, bs;
    SidechainBandConfig cf, cs;
    cf.frequencyHz = 1000.0f;
    cf.attackMs = 0.5f;
    cf.releaseMs = 50.0f;
    cf.thresholdDb = -40.0f;
    cf.isActive = true;
    cs.frequencyHz = 1000.0f;
    cs.attackMs = 200.0f;
    cs.releaseMs = 50.0f;
    cs.thresholdDb = -40.0f;
    cs.isActive = true;
    bf.push_back(cf);
    bs.push_back(cs);
    fast.setSidechainBands(bf);
    slow.setSidechainBands(bs);
    fast.setMode(UnmaskingMode::SidechainDynamic);
    slow.setMode(UnmaskingMode::SidechainDynamic);

    const std::size_t N = 64;
    std::vector<float> vocal(2 * N, 0.9f);
    std::vector<float> synthF(2 * N, 0.3f), synthS(2 * N, 0.3f);
    fast.processStereoInPlace(vocal.data(), synthF.data(), N);
    slow.processStereoInPlace(vocal.data(), synthS.data(), N);
    // fast should have more reduction magnitude
    EXPECT_LE(fast.lastBandReductionDb(0), slow.lastBandReductionDb(0));
}

TEST(SidechainUnmaskerTest, BuildSidechainBandsFromFormants) {
    FftAnalyzer::ProblemZones zones;
    zones.formantPeaks = {{750.0f, -10.0f}, {1300.0f, -12.0f}};
    auto bands = buildSidechainBandsFromFormants(zones);
    EXPECT_EQ(bands.size(), 2u);
}
