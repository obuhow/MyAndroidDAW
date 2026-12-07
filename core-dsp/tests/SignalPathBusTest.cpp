#include "dsp/SignalPath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <numbers>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {
constexpr double rate = 48000.0;
constexpr std::size_t block = 256;
constexpr std::size_t frames = 12 * block;
using Samples = std::vector<float>;

using PcmBlock = std::array<float, block * 2>;

enum class TrackInsert { None, Dynamic, Channel, Both };

struct VocalPair {
    std::array<PcmBlock, 2> pcm{};
    std::array<dsp::SignalPathTrack, 2> tracks{};

    explicit VocalPair(TrackInsert insert) {
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            auto &track = tracks[i];
            track.trackIndex = i + 4;
            track.trackId = i + 20;
            track.role = dsp::TrackRole::Vocal;
            track.data = pcm[i].data();
            track.numFrames = block;
            track.dynamicEqBandCount =
                insert == TrackInsert::Dynamic || insert == TrackInsert::Both ? 1 : 0;
            // Same style settings across vocals, different detector histories.
            track.dynamicEqBands[0] = {937.5f, 1.2f, -28.0f, 4.0f, 35.0f, 150.0f, -15.0f, true};
            track.eqActive = insert == TrackInsert::Channel || insert == TrackInsert::Both;
            track.eq.enabled = true;
            track.eq.hpfEnabled = true;
            track.eq.hpfFreqHz = 180.0f;
            track.eq.midGainDb = 7.0f;
        }
    }

    void fill(std::size_t blockIndex) {
        for (std::size_t f = 0; f < block; ++f) {
            const double phase = 2.0 * std::numbers::pi * (blockIndex * block + f) / rate;
            pcm[0][2 * f] = pcm[0][2 * f + 1] = 0.65f * std::sin(937.5 * phase + 0.3);
            pcm[1][2 * f] = pcm[1][2 * f + 1] = 0.08f * std::sin(562.5 * phase + 0.8);
        }
    }
};

PcmBlock render(dsp::SignalPath &path, std::span<const dsp::SignalPathTrack> tracks) {
    PcmBlock out{};
    dsp::MasterLimiterParams limiter{};
    limiter.enabled = false;
    path.process(tracks, out.data(), block, 1.0f, limiter, {});
    return out;
}

void expectSamePcm(std::string_view stage, const PcmBlock &actual, const PcmBlock &expected) {
    float maxAbsError = 0.0f;
    for (std::size_t i = 0; i < actual.size(); ++i) {
        ASSERT_TRUE(std::isfinite(actual[i]) && std::isfinite(expected[i]));
        maxAbsError = std::max(maxAbsError, std::abs(actual[i] - expected[i]));
    }
    std::cout << stage << ": maxAbsError PCM=" << maxAbsError << '\n';
    EXPECT_LE(maxAbsError, 2e-6f) << stage;
}

TEST(SignalPathBusTest, TrackStateSurvivesActiveListCompaction) {
    for (const auto &[name, insert] : {std::pair{"Dynamic EQ", TrackInsert::Dynamic},
                                       {"ChannelEq", TrackInsert::Channel},
                                       {"gate", TrackInsert::None},
                                       {"combined", TrackInsert::Both}}) {
        SCOPED_TRACE(name);
        std::cout << name << '\n';
        dsp::SignalPath actual;
        dsp::SignalPath control;
        actual.prepare(rate);
        control.prepare(rate);
        VocalPair input(insert);
        auto &[a, b] = input.tracks;
        a.mix.gain = 0.0f; // Train A's inserts but isolate B's post-gate PCM.
        b.mix.muted = insert == TrackInsert::None || insert == TrackInsert::Both;
        for (std::size_t i = 0; i < 32; ++i) {
            input.fill(i);
            render(actual, input.tracks);
            render(control, input.tracks);
        }
        input.fill(32);
        a.mix.muted = true;
        b.mix.muted = false;
        expectSamePcm("mute / compact", render(actual, std::span(input.tracks).last(1)),
                      render(control, input.tracks));

        input.fill(33);
        a.mix.muted = false;
        b.mix.solo = true;
        expectSamePcm("solo / reorder", render(actual, std::array{b, a}),
                      render(control, input.tracks));

        input.fill(34);
        expectSamePcm("solo / compact", render(actual, std::span(input.tracks).last(1)),
                      render(control, input.tracks));

        // Freeze B's insert clocks in both paths: Dynamic EQ skips silence;
        // ChannelEq must also be bypassed in the silent control.
        auto silentB = b;
        silentB.data = nullptr;
        silentB.eqActive = false;
        silentB.mix.solo = false;
        b.mix.solo = false;
        for (std::size_t i = 35; i < 38; ++i) {
            input.fill(i);
            render(actual, std::span(input.tracks).first(1));
            render(control, std::array{a, silentB});
        }
        input.fill(38);
        expectSamePcm("return after gap", render(actual, std::array{b, a}),
                      render(control, input.tracks));
    }
}

TEST(SignalPathBusTest, ReusedTrackSlotDoesNotInheritDspState) {
    for (const auto &[name, insert] : {std::pair{"Dynamic EQ", TrackInsert::Dynamic},
                                       {"ChannelEq", TrackInsert::Channel},
                                       {"gate", TrackInsert::None},
                                       {"combined", TrackInsert::Both}}) {
        SCOPED_TRACE(name);
        std::cout << name << '\n';
        dsp::SignalPath reused;
        dsp::SignalPath clean;
        reused.prepare(rate);
        clean.prepare(rate);
        VocalPair input(insert);
        auto &[a, b] = input.tracks;
        b.trackIndex = a.trackIndex;
        // A and B use the same insert settings; only the owner and PCM change.
        a.mix.muted = insert == TrackInsert::None || insert == TrackInsert::Both;
        for (std::size_t i = 0; i < 32; ++i) {
            input.fill(i);
            render(reused, std::span(input.tracks).first(1));
        }
        // No observable empty block is required between deletion and replacement.
        for (std::size_t i = 32; i < 512; ++i) {
            input.fill(i);
            const auto active = std::span(input.tracks).last(1);
            const auto actual = render(reused, active);
            const auto expected = render(clean, active);
            if (i == 32) {
                expectSamePcm("replacement first block", actual, expected);
            }
            if (i == 511) {
                expectSamePcm("replacement settled", actual, expected);
            }
        }
    }
}

Samples renderKeysPartition(const Samples &vocal, const Samples &keys, std::span<const float> gains,
                            dsp::UnmaskingMode mode) {
    dsp::SignalPath path;
    path.prepare(rate);
    std::array<dsp::SignalPathTrack, 4> tracks{};
    tracks[0].role = dsp::TrackRole::Vocal;
    tracks[0].mix.gain = 0.2f;
    for (std::size_t i = 0; i < gains.size(); ++i) {
        auto &track = tracks[i + 1];
        track.role = dsp::TrackRole::Keys;
        track.mix.gain = gains[i];
        track.mix.pan = 0.25f;
        track.unmaskMode = mode;
        if (mode == dsp::UnmaskingMode::StaticCarve) {
            track.staticCarveBandCount = 1;
            track.staticCarveBands[0] = {937.5f, -9.0f, 2.0f, true};
        } else {
            track.unmaskBandCount = 1;
            track.unmaskBands[0] = {937.5f, 2.0f, -36.0f, 4.0f, 20.0f, 50.0f, -12.0f, true};
        }
    }

    Samples out(frames * 2);
    const auto active = std::span(tracks).first(gains.size() + 1);
    for (std::size_t offset = 0; offset < frames; offset += block) {
        tracks[0].data = vocal.data() + offset * 2;
        for (auto &track : active.subspan(1)) {
            track.data = keys.data() + offset * 2;
        }
        for (auto &track : active) {
            track.numFrames = block;
        }
        path.process(active, out.data() + offset * 2, block, 1.0f, {}, {});
    }
    return out;
}

TEST(SignalPathBusTest, KeysBusIndependentOfTrackPartition) {
    Samples vocal(frames * 2);
    Samples keys(frames * 2);
    for (std::size_t f = 0; f < frames; ++f) {
        const double phase = 2.0 * std::numbers::pi * static_cast<double>(f) / block;
        vocal[2 * f] = 0.14f + 0.04f * static_cast<float>(std::sin(phase * 2));
        vocal[2 * f + 1] = -0.11f;
        keys[2 * f] = 0.17f * static_cast<float>(std::sin(phase * 5 + 0.3));
        keys[2 * f + 1] = 0.23f * static_cast<float>(std::cos(phase * 5));
    }
    // Powers of two and quarter + quarter + half give the same post-pan PCM
    // before filtering, including the order of float accumulation.
    const std::array one{1.0f};
    const std::array two{0.5f, 0.5f};
    const std::array three{0.25f, 0.25f, 0.5f};
    for (const auto mode :
         {dsp::UnmaskingMode::StaticCarve, dsp::UnmaskingMode::SidechainDynamic}) {
        const char *name =
            mode == dsp::UnmaskingMode::StaticCarve ? "StaticCarve" : "SidechainDynamic";
        const auto expected = renderKeysPartition(vocal, keys, one, mode);
        for (const auto partition : {std::span<const float>(two), std::span<const float>(three)}) {
            SCOPED_TRACE(name);
            SCOPED_TRACE(partition.size());
            const auto actual = renderKeysPartition(vocal, keys, partition, mode);
            float maxAbsError = 0.0f;
            double squaredError = 0.0;
            for (std::size_t i = 0; i < expected.size(); ++i) {
                ASSERT_TRUE(std::isfinite(expected[i]) && std::isfinite(actual[i]));
                const float error = actual[i] - expected[i];
                maxAbsError = std::max(maxAbsError, std::abs(error));
                squaredError += static_cast<double>(error) * error;
            }
            std::cout << name << " 1 vs " << partition.size()
                      << " Keys: maxAbsError PCM=" << maxAbsError
                      << ", RMS error=" << std::sqrt(squaredError / expected.size()) << '\n';
            EXPECT_LE(maxAbsError, 2e-6f);
        }
    }
}

TEST(SignalPathBusTest, DryVocalKeyRespectsAudibility) {
    constexpr float cutLimit = -18.0f;
    std::array<float, block> vocal{};
    std::array<float, block> keys{};
    for (std::size_t f = 0; f < block; ++f) {
        const double phase = 2.0 * std::numbers::pi * static_cast<double>(f) / block;
        vocal[f] = 0.16f * static_cast<float>(std::sin(phase * 2));
        keys[f] = 0.20f * static_cast<float>(std::sin(phase * 5));
    }
    dsp::SignalPathTrack keysTrack;
    keysTrack.role = dsp::TrackRole::Keys;
    keysTrack.data = keys.data();
    keysTrack.channels = 1;
    keysTrack.numFrames = block;
    keysTrack.mix.pan = 1.0f;
    keysTrack.unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
    keysTrack.unmaskBandCount = 1;
    keysTrack.unmaskBands[0] = {937.5f, 2.0f, -36.0f, 1.5f, 2.0f, 50.0f, cutLimit, true};

    dsp::SignalPathTrack vocalTrack;
    vocalTrack.role = dsp::TrackRole::Vocal;
    vocalTrack.data = vocal.data();
    vocalTrack.channels = 1;
    vocalTrack.numFrames = block;
    vocalTrack.mix.pan = -1.0f; // Right channel carries only Keys.

    auto rms = [](std::span<const float> pcm) {
        double energy = 0;
        for (float sample : pcm)
            energy += static_cast<double>(sample) * sample;
        return std::sqrt(energy / pcm.size());
    };
    struct Measurement {
        double keyRms;
        float reductionDb;
        double keysRms;
    };
    dsp::SignalPath path;
    path.prepare(rate);
    auto render = [&](std::span<const dsp::SignalPathTrack> tracks, int blocks) {
        std::array<float, 2 * block> out{};
        for (int i = 0; i < blocks; ++i)
            path.process(tracks, out.data(), block, 1.0f, {}, {});
        std::array<float, block> right{};
        for (std::size_t f = 0; f < block; ++f)
            right[f] = out[2 * f + 1];
        return Measurement{rms(path.lastDryVocalKey()), path.lastUnmaskReductionDb(), rms(right)};
    };
    constexpr int settle = 100; // Over ten detector release time constants.
    const auto reference = render(std::span(&keysTrack, 1), settle);
    ASSERT_GT(reference.keysRms, 0.1);
    const auto print = [&](const char *label, Measurement m) {
        std::cout << label << " key RMS=" << m.keyRms << ", reduction=" << m.reductionDb
                  << " dB, Keys RMS=" << m.keysRms
                  << ", Keys attenuation=" << 20.0 * std::log10(m.keysRms / reference.keysRms)
                  << " dB\n";
    };
    print("Never keyed", reference);
    std::array tracks{keysTrack, vocalTrack};
    const auto active = render(tracks, settle);
    print("Audible", active);
    EXPECT_NEAR(active.keyRms, 0.16 / std::sqrt(2.0), 1e-7);
    EXPECT_LT(active.reductionDb, -2.0f);
    EXPECT_GT(active.reductionDb, cutLimit + 1.0f);
    EXPECT_LT(active.keysRms, 0.8 * reference.keysRms);

    tracks[1].mix.pan = 1.0f;
    EXPECT_DOUBLE_EQ(render(tracks, 1).keyRms, active.keyRms);
    tracks[1] = vocalTrack;

    for (const std::string_view mode : {"Absent", "Muted", "Solo excluded", "Zero gain"}) {
        SCOPED_TRACE(mode);
        tracks = {keysTrack, vocalTrack};
        if (mode == "Solo excluded")
            tracks[0].mix.solo = tracks[1].mix.solo = true;
        render(tracks, settle);
        tracks[1].mix.muted = mode == "Muted";
        if (mode == "Zero gain")
            tracks[1].mix.gain = 0;
        tracks[1].mix.solo = false;
        const auto remaining = std::span(tracks).first(mode == "Absent" ? 1 : 2);
        const auto first = render(remaining, 1);
        EXPECT_EQ(first.keyRms, 0.0);
        EXPECT_LT(first.reductionDb, -1.0f); // Release is still in progress.
        const auto released = render(remaining, settle);
        print(mode.data(), released);
        EXPECT_EQ(released.keyRms, 0.0);
        EXPECT_EQ(released.reductionDb, reference.reductionDb);
        EXPECT_NEAR(released.keysRms, reference.keysRms, 1e-7);
    }

    tracks = {keysTrack, vocalTrack};
    tracks[1].mix.gain = std::pow(10.0f, -12.0f / 20.0f);
    const auto quieter = render(tracks, settle);
    print("Gain -12 dB", quieter);
    EXPECT_NEAR(20.0 * std::log10(quieter.keyRms / active.keyRms), -12.0, 0.1);
    EXPECT_LT(quieter.reductionDb, -0.5f);
    EXPECT_GT(quieter.reductionDb, active.reductionDb + 1.0f);
    EXPECT_GT(quieter.keysRms, 1.1 * active.keysRms);

    // A mono and a stereo Vocal sum per channel; an inaudible third Vocal adds nothing.
    std::array<float, 2 * block> stereo{};
    for (std::size_t f = 0; f < block; ++f) {
        stereo[2 * f] = -vocal[f];
        stereo[2 * f + 1] = 0.5f * vocal[f];
    }
    auto secondVocal = vocalTrack;
    secondVocal.channels = 2;
    secondVocal.data = stereo.data();
    secondVocal.mix.gain = 0.5f;
    auto mutedVocal = vocalTrack;
    mutedVocal.mix.muted = true;
    render(std::array{keysTrack, vocalTrack, secondVocal, mutedVocal}, 1);
    const auto key = path.lastDryVocalKey();
    ASSERT_EQ(key.size(), 2 * block);
    float maxSumError = 0.0f;
    for (std::size_t f = 0; f < block; ++f) {
        maxSumError = std::max({maxSumError, std::abs(key[2 * f] - 0.5f * vocal[f]),
                                std::abs(key[2 * f + 1] - 1.25f * vocal[f])});
    }
    EXPECT_LE(maxSumError, 1e-7f);

    keysTrack.unmaskMode = dsp::UnmaskingMode::StaticCarve;
    keysTrack.staticCarveBandCount = 1;
    keysTrack.staticCarveBands[0] = {937.5f, -6.0f, 2.0f, true};
    const auto carved = render(std::array{keysTrack, vocalTrack}, settle);
    const auto carvedWithoutVocal = render(std::span(&keysTrack, 1), settle);
    EXPECT_LT(carved.keysRms, 0.6 * reference.keysRms);
    EXPECT_NEAR(carved.keysRms, carvedWithoutVocal.keysRms, 1e-7);
}
} // namespace
