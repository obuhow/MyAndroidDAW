#include "dsp/m5/M5SignalPath.h"
#include "dsp/SignalPath.h"
#include "support/BreathGlueReference.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <numbers>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using dsp::m5::M5PathStatus;
using dsp::m5::M5PcmStatus;
using dsp::m5::M5SignalPath;
using dsp::m5::M5SignalPathConfig;

struct ConstantPcm {
    float value = 0.0F;
    std::size_t reads = 0;
    M5PcmStatus status = M5PcmStatus::Ready;
};

struct IndexedPcm {
    std::span<const float> samples{};
    std::size_t reads = 0;
    std::int64_t lastSample = -1;
    M5PcmStatus status = M5PcmStatus::Ready;
};

struct TestModulationProvider final : dsp::m5::ModulationControlProvider {
    bool vocalPresent = false;
    float envelope = 1.0F;

    std::uint64_t identity() const noexcept override { return 1; }
    std::int64_t sourceRange() const noexcept override { return 4096; }
    std::int32_t sampleRate() const noexcept override { return 48000; }
    std::int32_t windowSize() const noexcept override { return 2048; }
    std::int32_t hopSize() const noexcept override { return 512; }
    std::uint64_t frameCount() const noexcept override { return 1; }
    dsp::m5::M5ControlStatus lookupAtSample(std::int64_t sample,
                                            dsp::m5::ModulationFrame &out) const noexcept override {
        out = dsp::m5::ModulationFrame::neutral();
        if (!vocalPresent)
            return dsp::m5::M5ControlStatus::Neutral;
        out.frameIndex = sample;
        out.revision = 1;
        out.validFlags = dsp::m5::ModulationFrame::ValidEnvelope;
        out.vocalEnvelope = envelope;
        return dsp::m5::M5ControlStatus::Valid;
    }
    dsp::m5::M5ControlStatus
    readFrameByIndex(std::uint64_t, dsp::m5::ModulationFrame &out) const noexcept override {
        out = dsp::m5::ModulationFrame::neutral();
        return vocalPresent ? dsp::m5::M5ControlStatus::Valid : dsp::m5::M5ControlStatus::Neutral;
    }
};

M5PcmStatus readyPcm(void *context, std::int64_t, std::span<float> output) noexcept {
    if (context == nullptr)
        return M5PcmStatus::Invalid;
    std::fill(output.begin(), output.end(), 0.0F);
    return M5PcmStatus::Ready;
}

M5PcmStatus constantPcm(void *context, std::int64_t, std::span<float> output) noexcept {
    auto *source = static_cast<ConstantPcm *>(context);
    if (source == nullptr)
        return M5PcmStatus::Invalid;
    ++source->reads;
    if (source->status != M5PcmStatus::Ready)
        return source->status;
    std::fill(output.begin(), output.end(), source->value);
    return M5PcmStatus::Ready;
}

M5PcmStatus indexedPcm(void *context, std::int64_t sample, std::span<float> output) noexcept {
    auto *source = static_cast<IndexedPcm *>(context);
    if (source == nullptr || sample < 0)
        return M5PcmStatus::Invalid;
    ++source->reads;
    source->lastSample = sample;
    if (source->status != M5PcmStatus::Ready)
        return source->status;
    const auto start = static_cast<std::size_t>(sample);
    if (start > source->samples.size() / 2 || output.size() > source->samples.size() - 2 * start)
        return M5PcmStatus::Missing;
    std::copy_n(source->samples.data() + 2 * start, output.size(), output.data());
    return M5PcmStatus::Ready;
}

M5SignalPathConfig activeConfig(IndexedPcm &bass, std::int32_t sampleRate, bool micro, bool glue) {
    M5SignalPathConfig config{};
    config.enabled = true;
    config.sampleRate = sampleRate;
    config.requireModulation = false;
    config.requireHarmonic = false;
    config.requireTunedBass = true;
    config.tunedBass = {.context = &bass,
                        .read = indexedPcm,
                        .identity = 1,
                        .expectedIdentity = 1,
                        .sampleRate = sampleRate,
                        .startSample = 0,
                        .endSample = static_cast<std::int64_t>(bass.samples.size() / 2)};
    config.microDetune.enabled = micro;
    config.microDetune.amplitudeMs = 0.0;
    config.glue.enabled = glue;
    return config;
}

TEST(M5SignalPathTest, ProjectBassReplacementPreservesEveryOtherDryRole) {
    constexpr std::size_t frames = 64;
    constexpr float center = 0.7071067811865475244F;
    std::array<float, 2 * frames> bass{}, keys{}, vocal{}, other{}, prepared{}, output{};
    for (std::size_t i = 0; i < bass.size(); ++i) {
        bass[i] = static_cast<float>(i % 17) / 64.0F;
        keys[i] = -static_cast<float>(i % 11) / 64.0F;
        vocal[i] = static_cast<float>(i % 7) / 64.0F;
        other[i] = static_cast<float>(i % 5) / 64.0F;
    }
    const std::array tracks{
        dsp::SignalPathTrack{
            .data = bass.data(), .numFrames = frames, .role = dsp::TrackRole::Bass},
        dsp::SignalPathTrack{.data = other.data(), .numFrames = frames},
        dsp::SignalPathTrack{
            .data = keys.data(), .numFrames = frames, .role = dsp::TrackRole::Keys},
        dsp::SignalPathTrack{
            .data = vocal.data(), .numFrames = frames, .role = dsp::TrackRole::Vocal}};
    dsp::SignalPath path;
    path.prepare(48000);
    path.process(std::span(tracks).first(1), output.data(), frames, 1.0F, {}, {});
    for (std::size_t i = 0; i < output.size(); ++i)
        EXPECT_NEAR(output[i], bass[i] * center, 2e-6F) << i;

    IndexedPcm source{prepared};
    path.prepare(48000);
    ASSERT_TRUE(path.configureM5(activeConfig(source, 48000, false, false)));
    for (const auto trackCount : {1U, 2U, 4U}) {
        for (std::size_t i = 0; i < prepared.size(); ++i)
            prepared[i] = trackCount == 1 ? bass[i] * center : -0.5F * bass[i];
        path.setM5ProjectSample(0);
        path.process(std::span(tracks).first(trackCount), output.data(), frames, 1.0F, {}, {});
        for (std::size_t i = 0; i < output.size(); ++i) {
            const auto otherDry = trackCount >= 2 ? other[i] : 0.0F;
            const auto keysAndVocal = trackCount == 4 ? keys[i] + vocal[i] : 0.0F;
            EXPECT_NEAR(output[i], prepared[i] + (otherDry + keysAndVocal) * center, 2e-6F)
                << trackCount << " tracks, sample " << i;
        }
    }
    EXPECT_EQ(source.reads, 3U);
}

TEST(M5SignalPathTest, KeysRoleUsesPreparedKeysPcmAndLeavesBassDry) {
    constexpr std::size_t frames = 32;
    std::array<float, 2 * frames> bass{}, riff{}, vocal{}, vocalKey{}, other{}, wet{}, master{};
    std::fill(bass.begin(), bass.end(), 0.25F);
    std::fill(riff.begin(), riff.end(), 0.75F);

    ConstantPcm tunedKeys{.value = -0.5F};
    M5SignalPathConfig config{
        .enabled = true,
        .requireModulation = false,
        .requireHarmonic = false,
        .requireTunedBass = false,
        .requireTunedKeys = true,
        .sampleRate = 48000,
        .tunedKeys = {&tunedKeys, constantPcm, 1, 1, 48000, 0, frames, true},
        .keysRolesEnabled = true,
    };
    M5SignalPath path;
    ASSERT_TRUE(path.prepare(config));
    ASSERT_EQ(path.status(), M5PathStatus::Ready);

    ASSERT_EQ(path.processInterleaved(bass.data(), riff.data(), vocal.data(), vocalKey.data(),
                                      other.data(), wet.data(), master.data(), frames),
              M5PathStatus::Ready);
    for (const auto sample : master)
        EXPECT_FLOAT_EQ(sample, -0.25F);
    EXPECT_EQ(tunedKeys.reads, 1U);
}

TEST(M5SignalPathTest, StaticRiffCarveNeverAttenuatesBass) {
    constexpr std::size_t frames = 256;
    std::array<float, 2 * frames> bass{}, riff{}, vocal{}, vocalKey{}, other{}, wet{}, master{};
    for (std::size_t i = 0; i < frames; ++i) {
        const auto phase = 2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / 48000.0;
        bass[2 * i] = static_cast<float>(std::sin(phase));
        bass[2 * i + 1] = static_cast<float>(0.7 * std::sin(phase));
        riff[2 * i] = bass[2 * i];
        riff[2 * i + 1] = bass[2 * i + 1];
    }

    M5SignalPathConfig config{.enabled = true,
                              .requireModulation = false,
                              .requireHarmonic = false,
                              .requireTunedBass = false,
                              .sampleRate = 48000,
                              .keysRolesEnabled = true,
                              .bassProtection01 = 0.5F,
                              .riffMaxCutDb = 12.0F,
                              .riffUnmaskMode = dsp::UnmaskingMode::StaticCarve,
                              .riffStaticBandCount = 1};
    config.riffStaticBands[0] = {
        .frequencyHz = 1000.0F, .gainDb = -12.0F, .q = 1.0F, .isActive = true};

    M5SignalPath path;
    ASSERT_TRUE(path.prepare(config));
    ASSERT_EQ(path.status(), M5PathStatus::Ready);
    std::fill(riff.begin(), riff.end(), 0.0F);
    ASSERT_EQ(path.processInterleaved(bass.data(), riff.data(), vocal.data(), vocalKey.data(),
                                      other.data(), wet.data(), master.data(), frames),
              M5PathStatus::Ready);
    for (std::size_t i = 0; i < master.size(); ++i)
        EXPECT_NEAR(master[i], bass[i], 1e-6F) << i;

    std::fill(bass.begin(), bass.end(), 0.0F);
    std::fill(riff.begin(), riff.end(), 0.0F);
    for (std::size_t i = 0; i < frames; ++i) {
        const auto phase = 2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / 48000.0;
        riff[2 * i] = static_cast<float>(std::sin(phase));
        riff[2 * i + 1] = static_cast<float>(0.7 * std::sin(phase));
    }
    std::fill(wet.begin(), wet.end(), 0.0F);
    std::fill(master.begin(), master.end(), 0.0F);
    M5SignalPath riffPath;
    ASSERT_TRUE(riffPath.prepare(config));
    ASSERT_EQ(riffPath.processInterleaved(bass.data(), riff.data(), vocal.data(), vocalKey.data(),
                                          other.data(), wet.data(), master.data(), frames),
              M5PathStatus::Ready);
    float riffCarveError = 0.0F;
    for (std::size_t i = 0; i < master.size(); ++i)
        riffCarveError = std::max(riffCarveError, std::abs(master[i] - riff[i]));
    EXPECT_GT(riffCarveError, 1e-2F);
}

TEST(M5SignalPathTest, BassProtectionIsVocalConditionedInDynamicMode) {
    constexpr std::size_t frames = 512;
    std::array<float, 2 * frames> bass{}, riff{}, vocal{}, vocalKey{}, other{}, wet{}, master{};
    for (std::size_t i = 0; i < frames; ++i) {
        const auto phase = 2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / 48000.0;
        bass[2 * i] = static_cast<float>(std::sin(phase));
        bass[2 * i + 1] = static_cast<float>(0.7 * std::sin(phase));
    }

    TestModulationProvider modulation;
    const auto render = [&](bool vocalPresent, float protection, bool dynamic, float riffDuckDb) {
        modulation.vocalPresent = vocalPresent;
        M5SignalPathConfig config{.enabled = true,
                                  .requireModulation = true,
                                  .requireHarmonic = false,
                                  .requireTunedBass = false,
                                  .sampleRate = 48000,
                                  .modulationRevision = 1,
                                  .modulation = &modulation,
                                  .keysRolesEnabled = true,
                                  .bassProtection01 = protection,
                                  .riffDuckDb = riffDuckDb,
                                  .riffUnmaskMode = dynamic ? dsp::UnmaskingMode::SidechainDynamic
                                                            : dsp::UnmaskingMode::Off,
                                  .riffSidechainBandCount = dynamic ? 1U : 0U};
        config.riffSidechainBands[0] = {.frequencyHz = 1000.0F,
                                        .q = 1.0F,
                                        .thresholdDb = -60.0F,
                                        .ratio = 4.0F,
                                        .attackMs = 0.5F,
                                        .releaseMs = 5.0F,
                                        .maxReductionDb = -12.0F,
                                        .isActive = true};
        std::fill(riff.begin(), riff.end(), 0.0F);
        std::fill(vocal.begin(), vocal.end(), 0.0F);
        for (std::size_t i = 0; i < frames; ++i) {
            const auto phase = 2.0 * std::numbers::pi * 1000.0 * static_cast<double>(i) / 48000.0;
            vocalKey[2 * i] = vocalPresent ? static_cast<float>(std::sin(phase)) : 0.0F;
            vocalKey[2 * i + 1] = vocalPresent ? static_cast<float>(0.7 * std::sin(phase)) : 0.0F;
        }
        std::fill(other.begin(), other.end(), 0.0F);
        std::fill(wet.begin(), wet.end(), 0.0F);
        std::fill(master.begin(), master.end(), 0.0F);

        M5SignalPath path;
        EXPECT_TRUE(path.prepare(config));
        EXPECT_EQ(path.status(), M5PathStatus::Ready);
        EXPECT_EQ(path.processInterleaved(bass.data(), riff.data(), vocal.data(), vocalKey.data(),
                                          other.data(), wet.data(), master.data(), frames),
                  M5PathStatus::Ready);
        return master;
    };

    const auto noVocal = render(false, 0.5F, true, 0.0F);
    const auto fullyProtected = render(true, 1.0F, true, 0.0F);
    const auto partiallyProtected = render(true, 0.5F, true, 0.0F);
    const auto duckNoVocal = render(false, 0.5F, false, 6.0F);
    const auto duckFullyProtected = render(true, 1.0F, false, 6.0F);
    const auto duckPartiallyProtected = render(true, 0.5F, false, 6.0F);
    float noVocalError = 0.0F;
    float fullProtectionError = 0.0F;
    float vocalAttenuation = 0.0F;
    float duckNoVocalError = 0.0F;
    float duckFullProtectionError = 0.0F;
    float duckVocalAttenuation = 0.0F;
    for (std::size_t i = 0; i < bass.size(); ++i) {
        noVocalError = std::max(noVocalError, std::abs(noVocal[i] - bass[i]));
        fullProtectionError = std::max(fullProtectionError, std::abs(fullyProtected[i] - bass[i]));
        vocalAttenuation =
            std::max(vocalAttenuation, std::abs(fullyProtected[i] - partiallyProtected[i]));
        duckNoVocalError = std::max(duckNoVocalError, std::abs(duckNoVocal[i] - bass[i]));
        duckFullProtectionError =
            std::max(duckFullProtectionError, std::abs(duckFullyProtected[i] - bass[i]));
        duckVocalAttenuation = std::max(
            duckVocalAttenuation, std::abs(duckFullyProtected[i] - duckPartiallyProtected[i]));
    }
    EXPECT_LT(noVocalError, 1e-5F);
    EXPECT_LT(fullProtectionError, 1e-5F);
    EXPECT_GT(vocalAttenuation, 0.05F);
    EXPECT_LT(duckNoVocalError, 1e-5F);
    EXPECT_LT(duckFullProtectionError, 1e-5F);
    EXPECT_GT(duckVocalAttenuation, 0.05F);
}

TEST(M5SignalPathTest, PreparedSmartWetFollowsStyleRampAndStereoIgnoresIt) {
    constexpr std::size_t frames = 128;
    constexpr std::size_t blocks = 64;
    std::array<float, 2 * frames> output{};
    ConstantPcm wet{.value = 0.0625F};
    M5SignalPathConfig config{.enabled = true,
                              .requireModulation = false,
                              .requireHarmonic = false,
                              .requireTunedBass = false,
                              .keysTailEnabled = true};
    config.keysTail = {&wet, constantPcm, 1, 1, 48000, 0, blocks * frames, true};
    dsp::SignalPath path;
    path.prepare(48000);
    const dsp::SmartReverbParams reverb{.enabled = true, .masterReverb = {.enabled = true}};
    ASSERT_TRUE(path.configureM5(config));
    for (std::size_t block = 0; block < blocks; ++block) {
        path.setM5ProjectSample(static_cast<std::int64_t>(block * frames));
        path.process({}, output.data(), frames, 1.0F, {}, reverb, 0.0F);
        ASSERT_EQ(path.m5Status(), M5PathStatus::Ready);
        for (std::size_t frame = 0; frame < frames; ++frame) {
            const double elapsed = static_cast<double>(block * frames + frame + 1);
            const auto expected = std::exp(-elapsed / 480.0) * wet.value;
            EXPECT_NEAR(output[2 * frame], expected, 2e-7);
            EXPECT_EQ(output[2 * frame], output[2 * frame + 1]);
        }
    }
    ASSERT_TRUE(path.configureM5(config));
    path.setM5ProjectSample(0);
    path.process({}, output.data(), frames, 1.0F, {}, reverb, 0.0F, true);
    ASSERT_EQ(path.m5Status(), M5PathStatus::Ready);
    EXPECT_TRUE(std::ranges::all_of(output, [&](float sample) { return sample == wet.value; }));
}

TEST(M5SignalPathTest, ProjectBassAndWetOwnershipCommitOnlyOnSuccessfulBlock) {
    constexpr std::size_t frames = 256;
    constexpr float center = 0.7071067811865475244F;
    std::array<float, 2 * frames> bass{}, keys{}, other{}, output{}, expected{};
    for (std::size_t i = 0; i < bass.size(); ++i) {
        bass[i] = static_cast<float>(i % 17) / 64.0F;
        keys[i] = -static_cast<float>(i % 11) / 64.0F;
        other[i] = static_cast<float>(i % 7) / 64.0F;
    }
    const std::array tracks{
        dsp::SignalPathTrack{.data = bass.data(),
                             .numFrames = frames,
                             .role = dsp::TrackRole::Bass,
                             .reverbSend = 0.4F},
        dsp::SignalPathTrack{.data = keys.data(),
                             .numFrames = frames,
                             .role = dsp::TrackRole::Keys,
                             .reverbSend = 0.65F},
        dsp::SignalPathTrack{.data = other.data(), .numFrames = frames, .reverbSend = 0.3F}};
    const dsp::SmartReverbParams reverb{.masterReverb = {.enabled = true, .returnGain = 0.5F}};
    ConstantPcm tuned{.value = -0.125F}, tail{.value = 0.0625F};
    M5SignalPathConfig config{.enabled = true,
                              .requireModulation = false,
                              .requireHarmonic = false,
                              .keysTailEnabled = true};
    config.tunedBass = {&tuned, constantPcm, 1, 1, 48000, 0, 4 * frames, true};
    config.keysTail = {&tail, constantPcm, 2, 2, 48000, 0, 4 * frames, true};
    dsp::SignalPath path, reference, readyReference;
    path.prepare(48000);
    reference.prepare(48000);
    readyReference.prepare(48000);
    ASSERT_TRUE(path.configureM5(config));
    ASSERT_TRUE(path.m5Applied());

    for (int block = 0; block < 24; ++block) {
        const auto blockInActivation = block % 4;
        const bool success = blockInActivation < 3;
        if (blockInActivation == 0) {
            ASSERT_TRUE(path.configureM5(config));
            readyReference.reset();
        }
        constexpr std::array failures{
            std::pair{M5PcmStatus::Missing, M5PathStatus::Missing},
            std::pair{M5PcmStatus::Stale, M5PathStatus::Stale},
            std::pair{M5PcmStatus::Invalid, M5PathStatus::Invalid},
            std::pair{M5PcmStatus::Unavailable, M5PathStatus::Unavailable},
        };
        const auto [pcmFailure, pathFailure] = failures[block / 4 % failures.size()];
        tail.status = success ? M5PcmStatus::Ready : pcmFailure;
        reference.process(tracks, expected.data(), frames, 1.0F, {}, reverb);
        if (success) {
            auto referenceTracks = tracks;
            referenceTracks[1].reverbSend = 0.0F;
            readyReference.process(referenceTracks, expected.data(), frames, 1.0F, {}, reverb);
        }
        path.setM5ProjectSample(blockInActivation * frames);
        path.process(tracks, output.data(), frames, 1.0F, {}, reverb);
        for (std::size_t i = 0; i < output.size(); ++i) {
            // Ready begins a fresh ordinary return without Keys. Fallback
            // uses the uninterrupted M4 return with all original sends.
            const auto dryAndTailDelta =
                success ? tuned.value - bass[i] * center + tail.value : 0.0F;
            EXPECT_NEAR(output[i], expected[i] + dryAndTailDelta, 2e-6F)
                << "block " << block << ", sample " << i;
        }
        if (success)
            continue;
        ASSERT_EQ(path.m5Status(), pathFailure);
        const auto bassReads = tuned.reads;
        const auto tailReads = tail.reads;
        tail.status = M5PcmStatus::Ready;
        reference.process(tracks, expected.data(), frames, 1.0F, {}, reverb);
        path.setM5ProjectSample(0);
        path.process(tracks, output.data(), frames, 1.0F, {}, reverb);
        EXPECT_EQ(path.m5Status(), pathFailure);
        EXPECT_EQ(tuned.reads, bassReads);
        EXPECT_EQ(tail.reads, tailReads);
        float referencePeak = 0.0F, maxAbs = 0.0F;
        std::size_t nonFinite = 0;
        for (std::size_t i = 0; i < output.size(); ++i) {
            referencePeak = std::max(referencePeak, std::abs(expected[i]));
            maxAbs = std::max(maxAbs, std::abs(output[i] - expected[i]));
            nonFinite += !std::isfinite(output[i]) || !std::isfinite(expected[i]);
        }
        EXPECT_EQ(nonFinite, 0U);
        EXPECT_GT(referencePeak, 1.0e-3F);
        EXPECT_LE(maxAbs, 2.0e-6F);
        std::cout << "R1 resource restored start=0 status=" << static_cast<int>(path.m5Status())
                  << " bassReads=" << tuned.reads << " tailReads=" << tail.reads
                  << " referencePeak=" << referencePeak << " maxAbs=" << maxAbs
                  << " nonFinite=" << nonFinite << '\n';
    }
    EXPECT_EQ(tuned.reads, 24U);
    EXPECT_EQ(tail.reads, 24U); // Failure is injected after the prepared Bass read.
}

TEST(M5SignalPathTest, LegacyMirrorUsesEnvelopeAndUnavailableAutoStaysNeutral) {
    constexpr std::size_t frames = 2048;
    std::array<float, 2 * frames> riff{}, legacy{}, autoWithoutCalibration{}, dry{};
    for (std::size_t i = 0; i < riff.size(); ++i)
        riff[i] = 0.25F * std::sin(2.0 * std::numbers::pi * (i / 2) / 480.0);
    TestModulationProvider modulation;
    modulation.vocalPresent = true;
    M5SignalPathConfig config;
    config.enabled = true;
    config.requireTunedBass = config.requireHarmonic = false;
    config.modulation = &modulation;
    config.modulationRevision = modulation.identity();
    config.mirror.enabled = true;
    const dsp::SignalPathTrack track{
        .data = riff.data(), .numFrames = frames, .role = dsp::TrackRole::Keys};
    auto path = std::make_unique<dsp::SignalPath>();
    path->prepare(48000);
    const auto render = [&](auto &output) {
        path->reset();
        ASSERT_TRUE(path->configureM5(config));
        path->process(std::span(&track, 1), output.data(), frames, 1.0F, {}, {});
        EXPECT_EQ(path->m5Status(), M5PathStatus::Ready);
    };
    ASSERT_NO_FATAL_FAILURE(render(legacy));
    config.voiceProfile.enabled = true;
    config.voiceProfile.mode = dsp::m5::RegisterEstimator::Mode::Auto;
    ASSERT_NO_FATAL_FAILURE(render(autoWithoutCalibration));
    config.mirror.enabled = false;
    ASSERT_NO_FATAL_FAILURE(render(dry));
    float legacyPeakDelta = 0;
    for (std::size_t i = 0; i < legacy.size(); ++i)
        legacyPeakDelta = std::max(legacyPeakDelta, std::abs(legacy[i] - dry[i]));
    EXPECT_GT(legacyPeakDelta, 1e-4F);
    EXPECT_EQ(autoWithoutCalibration, dry);
}

TEST(M5SignalPathTest, BlockGateKeepsConfigurationButDetachRequiresFreshBorrowedSources) {
    constexpr std::size_t frames = 32;
    std::array<float, 2 * frames> bass{}, dry{}, output{}, m4Output{};
    bass.fill(0.5F);
    dry.fill(0.25F);
    const std::array tracks{dsp::SignalPathTrack{.data = dry.data(), .numFrames = frames}};
    dsp::SignalPath m4;
    m4.prepare(48000);
    m4.process(tracks, m4Output.data(), frames, 1.0F, {}, {});
    ASSERT_NE(m4Output[0], 0.0F);

    dsp::SignalPath path;
    path.prepare(48000);
    {
        IndexedPcm source{bass};
        ASSERT_TRUE(path.configureM5(activeConfig(source, 48000, true, false)));
        ASSERT_TRUE(path.m5Applied());
        ASSERT_GT(path.m5LatencySamples(), 0);

        path.setM5BlockEnabled(false);
        EXPECT_FALSE(path.m5Applied());
        EXPECT_EQ(path.m5LatencySamples(), 0);
        path.process(tracks, output.data(), frames, 1.0F, {}, {});
        EXPECT_EQ(source.reads, 0U);
        EXPECT_EQ(output, m4Output);

        path.setM5BlockEnabled(true);
        ASSERT_TRUE(path.m5Applied());
        path.setM5ProjectSample(0);
        path.process(tracks, output.data(), frames, 1.0F, {}, {});
        EXPECT_EQ(source.reads, 1U);
        path.detachM5();
    }

    path.setM5BlockEnabled(true);
    ASSERT_FALSE(path.m5Applied());
    EXPECT_EQ(path.m5Status(), M5PathStatus::Disabled);
    EXPECT_EQ(path.m5LatencySamples(), 0);
    path.setM5ProjectSample(0);
    path.process(tracks, output.data(), frames, 1.0F, {}, {});
    EXPECT_EQ(output, m4Output);

    IndexedPcm replacement{bass};
    ASSERT_TRUE(path.configureM5(activeConfig(replacement, 48000, false, false)));
    ASSERT_TRUE(path.m5Applied());
    path.process(tracks, output.data(), frames, 1.0F, {}, {});
    EXPECT_EQ(replacement.reads, 1U);
    path.detachM5();
}

TEST(M5SignalPathTest, DisabledTopologyHasNoLatencyAndDoesNotReadSources) {
    M5SignalPath path;
    M5SignalPathConfig config{};
    ASSERT_TRUE(path.prepare(config));
    EXPECT_EQ(path.status(), M5PathStatus::Disabled);
    EXPECT_EQ(path.latencySamples(), 0);
    const dsp::m5::VoiceProfileProjection profileProjection;
    EXPECT_EQ(path.preparedBytes(),
              sizeof(M5SignalPath) + profileProjection.allocatedBufferBytes());
}

TEST(M5SignalPathTest, MissingRequiredStreamsNeverProcessesPartialOutput) {
    constexpr std::size_t frames = 8;
    constexpr std::size_t channels = 2;
    M5SignalPath path;
    M5SignalPathConfig config{};
    config.enabled = true;
    config.requireModulation = false;
    config.requireHarmonic = false;
    config.requireTunedBass = true;
    ASSERT_TRUE(path.prepare(config));
    EXPECT_EQ(path.status(), M5PathStatus::Missing);
    std::array<float, frames * channels> bass{};
    std::array<float, frames * channels> riff{};
    std::array<float, frames * channels> vocal{};
    std::array<float, frames * channels> vocalKey{};
    std::array<float, frames * channels> other{};
    std::array<float, frames * channels> wet;
    std::array<float, frames * channels> master;
    wet.fill(7.0F);
    master.fill(7.0F);
    EXPECT_NE(path.processInterleaved(bass.data(), riff.data(), vocal.data(), vocalKey.data(),
                                      other.data(), wet.data(), master.data(), frames),
              M5PathStatus::Ready);
    for (const auto value : wet)
        EXPECT_EQ(value, 7.0F);
    for (const auto value : master)
        EXPECT_EQ(value, 7.0F);
}

TEST(M5SignalPathTest, UnsupportedRateIsRejectedBeforePreparation) {
    M5SignalPath path;
    M5SignalPathConfig config{};
    config.enabled = true;
    config.sampleRate = 96000;
    EXPECT_FALSE(path.prepare(config));
    EXPECT_EQ(path.status(), M5PathStatus::Invalid);
}

TEST(M5SignalPathTest, SerialPdcUsesMicroDetuneAndGlueAtBothSupportedRates) {
    for (const auto &rateAndExpected : {std::pair{44100, 58LL}, std::pair{48000, 59LL}}) {
        M5SignalPath path;
        M5SignalPathConfig config{};
        config.enabled = true;
        config.sampleRate = rateAndExpected.first;
        config.requireModulation = false;
        config.requireHarmonic = false;
        config.requireTunedBass = false;
        config.microDetune.enabled = true;
        config.glue.enabled = true;
        ASSERT_TRUE(path.prepare(config));
        EXPECT_EQ(path.status(), M5PathStatus::Ready);
        EXPECT_EQ(path.latencySamples(), rateAndExpected.second);
    }
}

TEST(M5SignalPathTest, PreparedPcmIdentityAndRangeFailuresAreExplicit) {
    std::uint8_t owner = 0;
    M5SignalPathConfig config{};
    config.enabled = true;
    config.requireModulation = false;
    config.requireHarmonic = false;
    config.requireTunedBass = true;
    config.tunedBass = {.context = &owner,
                        .read = readyPcm,
                        .identity = 9,
                        .expectedIdentity = 10,
                        .sampleRate = 48000,
                        .startSample = 0,
                        .endSample = 64};

    auto stale = std::make_unique<M5SignalPath>();
    ASSERT_TRUE(stale->prepare(config));
    EXPECT_EQ(stale->status(), M5PathStatus::Stale);

    config.tunedBass.expectedIdentity = config.tunedBass.identity;
    config.tunedBass.sampleRate = 44100;
    auto invalid = std::make_unique<M5SignalPath>();
    ASSERT_TRUE(invalid->prepare(config));
    EXPECT_EQ(invalid->status(), M5PathStatus::Invalid);

    config.tunedBass.sampleRate = 48000;
    auto outOfRange = std::make_unique<M5SignalPath>();
    ASSERT_TRUE(outOfRange->prepare(config));
    EXPECT_EQ(outOfRange->status(), M5PathStatus::Ready);
    std::array<float, 16> stereo{};
    outOfRange->setProjectSample(60);
    EXPECT_EQ(outOfRange->processInterleaved(stereo.data(), stereo.data(), stereo.data(),
                                             stereo.data(), stereo.data(), stereo.data(),
                                             stereo.data(), stereo.size() / 2),
              M5PathStatus::Missing);
}

TEST(M5SignalPathTest, ActiveSignalPathRoutesPreparedBassAndLeavesRiffAdaptiveInput) {
    ConstantPcm preparedBass{.value = 0.25F};
    M5SignalPathConfig config{};
    config.enabled = true;
    config.requireModulation = false;
    config.requireHarmonic = false;
    config.requireTunedBass = true;
    config.tunedBass = {.context = &preparedBass,
                        .read = constantPcm,
                        .identity = 1,
                        .expectedIdentity = 1,
                        .sampleRate = 48000,
                        .startSample = 0,
                        .endSample = 64,
                        .required = true};
    config.microDetune.enabled = false;
    config.glue.enabled = false;

    dsp::SignalPath path;
    path.prepare(48000.0);
    ASSERT_TRUE(path.configureM5(config));
    ASSERT_EQ(path.m5Status(), M5PathStatus::Ready);

    constexpr std::size_t frames = 8;
    std::array<float, frames * 2> bass{};
    std::array<float, frames * 2> riff{};
    std::array<float, frames * 2> output{};
    bass.fill(0.75F);
    riff.fill(0.50F);
    std::array<dsp::SignalPathTrack, 2> tracks{};
    tracks[0].data = bass.data();
    tracks[0].numFrames = frames;
    tracks[0].trackIndex = 0;
    tracks[0].trackId = 1;
    tracks[0].role = dsp::TrackRole::Keys;
    tracks[0].m5KeysRole = dsp::M5KeysRole::Bass;
    tracks[1].data = riff.data();
    tracks[1].numFrames = frames;
    tracks[1].trackIndex = 1;
    tracks[1].trackId = 2;
    tracks[1].role = dsp::TrackRole::Keys;
    tracks[1].m5KeysRole = dsp::M5KeysRole::Riff;

    dsp::MasterLimiterParams limiter{};
    dsp::SmartReverbParams reverb{};
    path.process(tracks, output.data(), frames, 1.0F, limiter, reverb);

    ASSERT_EQ(preparedBass.reads, 1U);
    for (const float sample : output)
        EXPECT_NEAR(sample, 0.25F + 0.50F * std::sqrt(0.5F), 1.0e-6F);
}

TEST(M5SignalPathTest, FailedPreparedReadFallsBackAtomicallyAndRecovers) {
    // Legacy registration name retained from the pre-Policy-C behavior. Recovery of the
    // resource no longer resumes M5 within the failed activation; only a new valid
    // stopped-boundary activation may clear the fallback latch.
    ConstantPcm preparedBass{.value = 0.25F};
    M5SignalPathConfig config{};
    config.enabled = true;
    config.requireModulation = false;
    config.requireHarmonic = false;
    config.requireTunedBass = true;
    config.tunedBass = {.context = &preparedBass,
                        .read = constantPcm,
                        .identity = 1,
                        .expectedIdentity = 1,
                        .sampleRate = 48000,
                        .startSample = 0,
                        .endSample = 64};

    dsp::SignalPath path;
    path.prepare(48000.0);
    ASSERT_TRUE(path.configureM5(config));

    constexpr std::size_t frames = 8;
    std::array<float, frames * 2> bass{};
    std::array<float, frames * 2> output{};
    bass.fill(0.75F);
    dsp::SignalPathTrack track{};
    track.data = bass.data();
    track.numFrames = frames;
    track.trackIndex = 0;
    track.trackId = 1;
    track.role = dsp::TrackRole::Keys;
    track.m5KeysRole = dsp::M5KeysRole::Bass;
    dsp::MasterLimiterParams limiter{};
    dsp::SmartReverbParams reverb{};

    path.process(std::span<const dsp::SignalPathTrack>(&track, 1), output.data(), frames, 1.0F,
                 limiter, reverb);
    const auto expected = 0.25F;
    for (const float sample : output)
        EXPECT_NEAR(sample, expected, 1.0e-6F);

    preparedBass.status = M5PcmStatus::Unavailable;
    output.fill(9.0F);
    path.process(std::span<const dsp::SignalPathTrack>(&track, 1), output.data(), frames, 1.0F,
                 limiter, reverb);
    for (const float sample : output)
        EXPECT_NEAR(sample, 0.75F * std::sqrt(0.5F), 1.0e-6F);

    preparedBass.status = M5PcmStatus::Ready;
    output.fill(9.0F);
    path.process(std::span<const dsp::SignalPathTrack>(&track, 1), output.data(), frames, 1.0F,
                 limiter, reverb);
    for (const float sample : output)
        EXPECT_NEAR(sample, 0.75F * std::sqrt(0.5F), 1.0e-6F);
    EXPECT_EQ(path.m5Status(), M5PathStatus::Unavailable);
}

TEST(M5SignalPathTest, ResourceRecoveryDoesNotResumeLatchedM5History) {
    constexpr std::size_t frames = 64;
    constexpr std::size_t blocks = 6;
    constexpr std::int64_t failureStart = 3 * frames;
    constexpr std::int64_t restorationStart = 4 * frames;
    std::array<float, 2 * frames * blocks> liveBass{}, preparedBass{};
    for (std::size_t frame = 0; frame < frames * blocks; ++frame) {
        const auto phase = static_cast<float>(frame % 53) / 53.0F;
        liveBass[2 * frame] = 0.18F + 0.21F * phase;
        liveBass[2 * frame + 1] = -0.16F + 0.13F * phase;
        preparedBass[2 * frame] = -0.31F + 0.17F * phase;
        preparedBass[2 * frame + 1] = 0.27F - 0.11F * phase;
    }

    IndexedPcm source{preparedBass};
    auto config = activeConfig(source, 48000, false, true);
    config.glue.mix = 0.65;
    dsp::SignalPath candidate, m4Reference;
    candidate.prepare(48000.0);
    m4Reference.prepare(48000.0);
    ASSERT_TRUE(candidate.configureM5(config));
    ASSERT_TRUE(candidate.m5Applied());
    const auto declaredLatency = candidate.m5LatencySamples();
    ASSERT_EQ(declaredLatency, 47);

    const dsp::SmartReverbParams reverb{.masterReverb = {.enabled = true, .returnGain = 0.35F}};
    std::array<float, 2 * frames> actual{}, expected{};
    struct Metrics {
        float referencePeak = 0.0F;
        float candidatePeak = 0.0F;
        float maxAbs = 0.0F;
        std::size_t nonFinite = 0;
    };
    const auto processBlock = [&](std::size_t block, bool available) {
        const auto start = static_cast<std::int64_t>(block * frames);
        source.status = available ? M5PcmStatus::Ready : M5PcmStatus::Unavailable;
        const dsp::SignalPathTrack track{.data = liveBass.data() + 2 * block * frames,
                                         .numFrames = frames,
                                         .trackIndex = 0,
                                         .trackId = 1,
                                         .role = dsp::TrackRole::Bass,
                                         .reverbSend = 0.4F};
        m4Reference.process(std::span(&track, 1), expected.data(), frames, 1.0F, {}, reverb);
        candidate.setM5ProjectSample(start);
        candidate.process(std::span(&track, 1), actual.data(), frames, 1.0F, {}, reverb);

        Metrics metrics{};
        for (std::size_t i = 0; i < actual.size(); ++i) {
            if (!std::isfinite(actual[i]) || !std::isfinite(expected[i])) {
                ++metrics.nonFinite;
                continue;
            }
            metrics.referencePeak = std::max(metrics.referencePeak, std::abs(expected[i]));
            metrics.candidatePeak = std::max(metrics.candidatePeak, std::abs(actual[i]));
            metrics.maxAbs = std::max(metrics.maxAbs, std::abs(actual[i] - expected[i]));
        }
        const auto result = candidate.m5Status();
        const auto effectiveLatency = result == M5PathStatus::Ready ? declaredLatency : 0;
        std::cout << "D2 block=[" << start << ',' << start + static_cast<std::int64_t>(frames)
                  << ") resource=" << (available ? "ready" : "unavailable")
                  << " requested=Glue applied=Glue result=" << static_cast<int>(result)
                  << " declaredLatency=" << declaredLatency
                  << " effectiveLatency=" << effectiveLatency << " frames=" << frames
                  << " interleavedSamples=" << actual.size()
                  << " referencePeak=" << metrics.referencePeak
                  << " candidatePeak=" << metrics.candidatePeak << " maxAbs=" << metrics.maxAbs
                  << " nonFinite=" << metrics.nonFinite << '\n';
        return std::pair{metrics, effectiveLatency};
    };

    std::pair<Metrics, std::int64_t> primed{};
    for (std::size_t block = 0; block < 3; ++block)
        primed = processBlock(block, true);
    EXPECT_EQ(primed.second, declaredLatency);
    EXPECT_GT(primed.first.maxAbs, 1.0e-3F); // M5 is active and distinguishable from M4.

    const auto failed = processBlock(3, false);
    EXPECT_EQ(failureStart, 192);
    EXPECT_EQ(candidate.m5Status(), M5PathStatus::Unavailable);
    EXPECT_EQ(failed.second, 0);
    EXPECT_EQ(failed.first.nonFinite, 0U);
    EXPECT_GT(failed.first.referencePeak, 1.0e-3F);
    EXPECT_LE(failed.first.maxAbs, 2.0e-6F);

    const auto restored = processBlock(4, true);
    EXPECT_EQ(restorationStart, 256);
    EXPECT_EQ(source.status, M5PcmStatus::Ready);
    EXPECT_EQ(candidate.m5Status(), M5PathStatus::Unavailable);
    EXPECT_EQ(restored.second, 0);
    EXPECT_EQ(restored.first.nonFinite, 0U);
    EXPECT_GT(restored.first.referencePeak, 1.0e-3F);
    EXPECT_LE(restored.first.maxAbs, 2.0e-6F);

    const auto continuation = processBlock(5, true);
    EXPECT_EQ(candidate.m5Status(), M5PathStatus::Unavailable);
    EXPECT_EQ(continuation.second, 0);
    EXPECT_EQ(continuation.first.nonFinite, 0U);
    EXPECT_GT(continuation.first.referencePeak, 1.0e-3F);
    EXPECT_LE(continuation.first.maxAbs, 2.0e-6F);
}

TEST(M5SignalPathTest, LatchedFallbackRestoresM4WetHistoryWhenM5OwnsKeysSend) {
    constexpr std::size_t frames = 64;
    constexpr std::size_t warmupBlocks = 24; // Beyond the master reverb's first comb delay.
    std::array<float, 2 * frames> live{}, actual{}, expected{}, dry{};
    std::array<float, 2 * frames *(warmupBlocks + 3)> prepared{}, silentWet{};
    live.fill(0.3F);
    prepared.fill(-0.2F);
    IndexedPcm source{prepared}, tail{silentWet};
    dsp::SignalPath candidate, m4, dryOnly;
    for (auto *path : {&candidate, &m4, &dryOnly})
        path->prepare(48000);
    auto config = activeConfig(source, 48000, false, true);
    config.keysTailEnabled = true;
    config.keysTail = config.tunedBass;
    config.keysTail.context = &tail;
    ASSERT_TRUE(candidate.configureM5(config));
    ASSERT_EQ(candidate.m5LatencySamples(), 47);
    const dsp::SmartReverbParams reverb{.masterReverb = {.enabled = true, .returnGain = 0.35F}};
    dsp::SignalPathTrack track{.data = live.data(),
                               .numFrames = frames,
                               .trackId = 1,
                               .role = dsp::TrackRole::Keys,
                               .reverbSend = 0.4F};
    const auto tracks = std::span(&track, 1);
    for (std::size_t block = 0; block < warmupBlocks + 3; ++block) {
        const auto start = static_cast<std::int64_t>(block * frames);
        source.status = block == warmupBlocks ? M5PcmStatus::Unavailable : M5PcmStatus::Ready;
        // At failure only the earlier Keys sends can excite the M4 reverb.
        if (block == warmupBlocks)
            track.reverbSend = 0;
        candidate.setM5ProjectSample(start);
        candidate.process(tracks, actual.data(), frames, 1.0F, {}, reverb);
        m4.process(tracks, expected.data(), frames, 1.0F, {}, reverb);
        dryOnly.process(tracks, dry.data(), frames, 1.0F, {}, {});
        if (block < warmupBlocks) {
            ASSERT_EQ(candidate.m5Status(), M5PathStatus::Ready);
            continue;
        }

        SCOPED_TRACE(start);
        EXPECT_EQ(candidate.m5Status(), M5PathStatus::Unavailable);
        EXPECT_EQ(candidate.m5LatencySamples(), 47);
        EXPECT_EQ(source.reads, warmupBlocks + 1);
        float dryPeak = 0.0F;
        float wetPeak = 0.0F;
        float maxAbs = 0.0F;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            ASSERT_TRUE(std::isfinite(actual[i]) && std::isfinite(expected[i]) &&
                        std::isfinite(dry[i]));
            dryPeak = std::max(dryPeak, std::abs(dry[i]));
            wetPeak = std::max(wetPeak, std::abs(expected[i] - dry[i]));
            maxAbs = std::max(maxAbs, std::abs(actual[i] - expected[i]));
        }
        EXPECT_GT(dryPeak, 1e-3F);
        EXPECT_GT(wetPeak, 1e-4F);
        EXPECT_LE(maxAbs, 2e-6F);
        std::cout << "B3 dry/wet: start=" << start << " dryPeak=" << dryPeak
                  << " wetPeak=" << wetPeak << " maxAbs=" << maxAbs << '\n';
    }
}

TEST(M5SignalPathTest, OrdinaryResetPreservesLatchedCompleteM4Fallback) {
    constexpr std::size_t frames = 64;
    constexpr std::size_t blocks = 3;
    std::array<float, 2 * frames * blocks> liveBass{}, preparedBass{};
    for (std::size_t frame = 0; frame < frames * blocks; ++frame) {
        const auto phase = static_cast<float>(frame % 41) / 41.0F;
        liveBass[2 * frame] = 0.13F + 0.19F * phase;
        liveBass[2 * frame + 1] = -0.21F + 0.14F * phase;
        preparedBass[2 * frame] = -0.28F + 0.16F * phase;
        preparedBass[2 * frame + 1] = 0.24F - 0.09F * phase;
    }

    IndexedPcm source{preparedBass};
    auto config = activeConfig(source, 48000, false, true);
    config.glue.mix = 0.65;
    dsp::SignalPath candidate, m4Reference;
    candidate.prepare(48000.0);
    m4Reference.prepare(48000.0);
    ASSERT_TRUE(candidate.configureM5(config));
    const auto declaredLatency = candidate.m5LatencySamples();
    ASSERT_EQ(declaredLatency, 47);
    const dsp::SmartReverbParams reverb{.masterReverb = {.enabled = true, .returnGain = 0.35F}};
    std::array<float, 2 * frames> actual{}, expected{};

    const auto processBlock = [&](std::size_t block) {
        const auto start = static_cast<std::int64_t>(block * frames);
        const dsp::SignalPathTrack track{.data = liveBass.data() + 2 * block * frames,
                                         .numFrames = frames,
                                         .trackIndex = 0,
                                         .trackId = 1,
                                         .role = dsp::TrackRole::Bass,
                                         .reverbSend = 0.4F};
        m4Reference.process(std::span(&track, 1), expected.data(), frames, 1.0F, {}, reverb);
        candidate.setM5ProjectSample(start);
        candidate.process(std::span(&track, 1), actual.data(), frames, 1.0F, {}, reverb);

        float referencePeak = 0.0F, candidatePeak = 0.0F, maxAbs = 0.0F;
        std::size_t nonFinite = 0;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            if (!std::isfinite(actual[i]) || !std::isfinite(expected[i])) {
                ++nonFinite;
                continue;
            }
            referencePeak = std::max(referencePeak, std::abs(expected[i]));
            candidatePeak = std::max(candidatePeak, std::abs(actual[i]));
            maxAbs = std::max(maxAbs, std::abs(actual[i] - expected[i]));
        }
        const auto result = candidate.m5Status();
        const auto effectiveLatency = result == M5PathStatus::Ready ? declaredLatency : 0;
        std::cout << "W01 block=[" << start << ',' << start + static_cast<std::int64_t>(frames)
                  << ") resource="
                  << (source.status == M5PcmStatus::Ready ? "ready" : "unavailable")
                  << " result=" << static_cast<int>(result)
                  << " declaredLatency=" << declaredLatency
                  << " effectiveLatency=" << effectiveLatency << " frames=" << frames
                  << " interleavedSamples=" << actual.size() << " referencePeak=" << referencePeak
                  << " candidatePeak=" << candidatePeak << " maxAbs=" << maxAbs
                  << " nonFinite=" << nonFinite << " preparedReads=" << source.reads << '\n';
        return std::array{referencePeak, candidatePeak, maxAbs, static_cast<float>(nonFinite),
                          static_cast<float>(effectiveLatency)};
    };

    const auto primed = processBlock(0);
    EXPECT_EQ(primed[4], static_cast<float>(declaredLatency));
    EXPECT_GT(primed[2], 1.0e-3F);

    source.status = M5PcmStatus::Unavailable;
    const auto failed = processBlock(1);
    EXPECT_EQ(candidate.m5Status(), M5PathStatus::Unavailable);
    EXPECT_EQ(failed[4], 0.0F);
    EXPECT_GT(failed[0], 1.0e-3F);
    EXPECT_EQ(failed[3], 0.0F);
    EXPECT_LE(failed[2], 2.0e-6F);
    ASSERT_EQ(source.reads, 2U);

    source.status = M5PcmStatus::Ready;
    candidate.reset();
    m4Reference.reset();
    const auto afterReset = processBlock(2);
    EXPECT_TRUE(candidate.m5Applied());
    EXPECT_EQ(candidate.m5LatencySamples(), declaredLatency);
    EXPECT_EQ(candidate.m5Status(), M5PathStatus::Unavailable);
    EXPECT_EQ(afterReset[4], 0.0F);
    EXPECT_GT(afterReset[0], 1.0e-3F);
    EXPECT_EQ(afterReset[3], 0.0F);
    EXPECT_LE(afterReset[2], 2.0e-6F);
    EXPECT_EQ(source.reads, 2U);
}

TEST(M5SignalPathTest, InvalidAndDetachedGraphsHideObsoleteFallbackStatusUntilValidActivation) {
    constexpr std::size_t frames = 64;
    std::array<float, 4 * frames> liveBass{}, preparedBass{};
    for (std::size_t i = 0; i < liveBass.size(); ++i) {
        liveBass[i] = 0.17F + static_cast<float>(i % 19) / 100.0F;
        preparedBass[i] = -0.23F + static_cast<float>(i % 17) / 90.0F;
    }
    const dsp::SignalPathTrack firstTrack{
        .data = liveBass.data(), .numFrames = frames, .role = dsp::TrackRole::Bass};
    const dsp::SignalPathTrack secondTrack{
        .data = liveBass.data() + 2 * frames, .numFrames = frames, .role = dsp::TrackRole::Bass};
    IndexedPcm source{preparedBass};
    auto valid = activeConfig(source, 48000, false, true);
    valid.glue.mix = 0.65;
    dsp::SignalPath path, m4Reference;
    path.prepare(48000);
    m4Reference.prepare(48000);
    ASSERT_TRUE(path.configureM5(valid));

    std::array<float, 2 * frames> actual{}, expected{};
    path.process(std::span(&firstTrack, 1), actual.data(), frames, 1.0F, {}, {});
    ASSERT_EQ(path.m5Status(), M5PathStatus::Ready);
    ASSERT_EQ(source.reads, 1U);
    source.status = M5PcmStatus::Unavailable;
    path.setM5ProjectSample(frames);
    path.process(std::span(&secondTrack, 1), actual.data(), frames, 1.0F, {}, {});
    ASSERT_EQ(path.m5Status(), M5PathStatus::Unavailable);
    ASSERT_EQ(source.reads, 2U);

    auto invalid = valid;
    invalid.glue.oversampling = 3;
    EXPECT_FALSE(path.configureM5(invalid));
    EXPECT_FALSE(path.m5Applied());
    EXPECT_EQ(path.m5Status(), M5PathStatus::Invalid);
    EXPECT_EQ(path.m5LatencySamples(), 0);
    source.status = M5PcmStatus::Ready;
    m4Reference.process(std::span(&secondTrack, 1), expected.data(), frames, 1.0F, {}, {});
    path.process(std::span(&secondTrack, 1), actual.data(), frames, 1.0F, {}, {});
    EXPECT_EQ(source.reads, 2U); // The invalid graph cannot retain or read the old borrow.
    float invalidReferencePeak = 0.0F, invalidCandidatePeak = 0.0F, invalidMaxAbs = 0.0F;
    std::size_t invalidNonFinite = 0;
    for (std::size_t i = 0; i < actual.size(); ++i) {
        invalidReferencePeak = std::max(invalidReferencePeak, std::abs(expected[i]));
        invalidCandidatePeak = std::max(invalidCandidatePeak, std::abs(actual[i]));
        invalidMaxAbs = std::max(invalidMaxAbs, std::abs(actual[i] - expected[i]));
        invalidNonFinite += !std::isfinite(actual[i]) || !std::isfinite(expected[i]);
        EXPECT_NEAR(actual[i], expected[i], 2e-6F) << "invalid sample " << i;
    }
    EXPECT_GT(invalidReferencePeak, 1.0e-3F);
    EXPECT_EQ(invalidNonFinite, 0U);

    path.detachM5();
    EXPECT_FALSE(path.m5Applied());
    EXPECT_EQ(path.m5Status(), M5PathStatus::Disabled);
    EXPECT_EQ(path.m5LatencySamples(), 0);
    path.setM5BlockEnabled(true);
    EXPECT_FALSE(path.m5Applied());
    EXPECT_EQ(path.m5Status(), M5PathStatus::Disabled);
    EXPECT_EQ(path.m5LatencySamples(), 0);

    ASSERT_TRUE(path.configureM5(M5SignalPathConfig{}));
    EXPECT_FALSE(path.m5Applied());
    EXPECT_EQ(path.m5Status(), M5PathStatus::Disabled);
    EXPECT_EQ(path.m5LatencySamples(), 0);

    IndexedPcm freshSource{preparedBass};
    auto freshConfig = activeConfig(freshSource, 48000, false, true);
    freshConfig.glue.mix = 0.65;
    dsp::SignalPath freshReference;
    freshReference.prepare(48000);
    ASSERT_TRUE(path.configureM5(valid));
    ASSERT_TRUE(freshReference.configureM5(freshConfig));
    path.setM5ProjectSample(0);
    freshReference.setM5ProjectSample(0);
    path.process(std::span(&firstTrack, 1), actual.data(), frames, 1.0F, {}, {});
    freshReference.process(std::span(&firstTrack, 1), expected.data(), frames, 1.0F, {}, {});
    EXPECT_EQ(path.m5Status(), M5PathStatus::Ready);
    EXPECT_EQ(path.m5LatencySamples(), 47);
    EXPECT_EQ(source.reads, 3U);
    EXPECT_EQ(freshSource.reads, 1U);
    float activeReferencePeak = 0.0F, activeCandidatePeak = 0.0F, activeMaxAbs = 0.0F;
    std::size_t activeNonFinite = 0;
    for (std::size_t i = 0; i < actual.size(); ++i) {
        activeReferencePeak = std::max(activeReferencePeak, std::abs(expected[i]));
        activeCandidatePeak = std::max(activeCandidatePeak, std::abs(actual[i]));
        activeMaxAbs = std::max(activeMaxAbs, std::abs(actual[i] - expected[i]));
        activeNonFinite += !std::isfinite(actual[i]) || !std::isfinite(expected[i]);
        EXPECT_NEAR(actual[i], expected[i], 2e-6F) << "reactivation sample " << i;
    }
    EXPECT_GT(activeReferencePeak, 1.0e-3F);
    EXPECT_EQ(activeNonFinite, 0U);
    std::cout << "W04 invalid block=[64,128) result=" << static_cast<int>(M5PathStatus::Invalid)
              << " declaredLatency=0 effectiveLatency=0 frames=" << frames
              << " interleavedSamples=" << actual.size()
              << " referencePeak=" << invalidReferencePeak
              << " candidatePeak=" << invalidCandidatePeak << " maxAbs=" << invalidMaxAbs
              << " nonFinite=" << invalidNonFinite << " preparedReads=" << 2 << '\n'
              << "W04 valid-reactivation block=[0,64) result="
              << static_cast<int>(M5PathStatus::Ready)
              << " declaredLatency=47 effectiveLatency=47 frames=" << frames
              << " interleavedSamples=" << actual.size() << " referencePeak=" << activeReferencePeak
              << " candidatePeak=" << activeCandidatePeak << " maxAbs=" << activeMaxAbs
              << " nonFinite=" << activeNonFinite << " preparedReads=" << source.reads << '\n';
}

TEST(M5SignalPathTest, BlockGateCannotCreateOrClearResourceFailureLatch) {
    constexpr std::size_t frames = 32;
    std::array<float, 6 * frames> liveBass{}, preparedBass{};
    liveBass.fill(0.31F);
    preparedBass.fill(-0.27F);
    IndexedPcm source{preparedBass};
    auto config = activeConfig(source, 48000, false, true);
    config.glue.mix = 0.65;
    dsp::SignalPath path, m4Reference;
    path.prepare(48000);
    m4Reference.prepare(48000);
    ASSERT_TRUE(path.configureM5(config));
    const auto declaredLatency = path.m5LatencySamples();
    ASSERT_EQ(declaredLatency, 47);
    const dsp::SignalPathTrack track{
        .data = liveBass.data(), .numFrames = frames, .role = dsp::TrackRole::Bass};
    std::array<float, 2 * frames> output{}, expected{};

    const auto compareM4 = [&] {
        m4Reference.process(std::span(&track, 1), expected.data(), frames, 1.0F, {}, {});
        float referencePeak = 0.0F, candidatePeak = 0.0F, maxAbs = 0.0F;
        std::size_t nonFinite = 0;
        for (std::size_t i = 0; i < output.size(); ++i) {
            referencePeak = std::max(referencePeak, std::abs(expected[i]));
            candidatePeak = std::max(candidatePeak, std::abs(output[i]));
            maxAbs = std::max(maxAbs, std::abs(output[i] - expected[i]));
            nonFinite += !std::isfinite(output[i]) || !std::isfinite(expected[i]);
        }
        EXPECT_GT(referencePeak, 1.0e-3F);
        EXPECT_EQ(nonFinite, 0U);
        EXPECT_LE(maxAbs, 2.0e-6F);
        return std::array{referencePeak, candidatePeak, maxAbs, static_cast<float>(nonFinite)};
    };

    path.setM5BlockEnabled(false);
    EXPECT_FALSE(path.m5Applied());
    EXPECT_EQ(path.m5Status(), M5PathStatus::Disabled);
    EXPECT_EQ(path.m5LatencySamples(), 0);
    path.process(std::span(&track, 1), output.data(), frames, 1.0F, {}, {});
    EXPECT_EQ(source.reads, 0U);
    const auto gated = compareM4();
    path.setM5BlockEnabled(true);
    ASSERT_TRUE(path.m5Applied());
    EXPECT_EQ(path.m5Status(), M5PathStatus::Ready);
    EXPECT_EQ(path.m5LatencySamples(), declaredLatency);
    path.process(std::span(&track, 1), output.data(), frames, 1.0F, {}, {});
    ASSERT_EQ(source.reads, 1U);
    ASSERT_EQ(path.m5Status(), M5PathStatus::Ready);

    source.status = M5PcmStatus::Unavailable;
    path.setM5ProjectSample(frames);
    path.process(std::span(&track, 1), output.data(), frames, 1.0F, {}, {});
    ASSERT_EQ(source.reads, 2U);
    ASSERT_EQ(path.m5Status(), M5PathStatus::Unavailable);
    const auto failed = compareM4();
    source.status = M5PcmStatus::Ready;
    path.setM5BlockEnabled(false);
    EXPECT_FALSE(path.m5Applied());
    EXPECT_EQ(path.m5Status(), M5PathStatus::Unavailable);
    EXPECT_EQ(path.m5LatencySamples(), 0);
    path.setM5BlockEnabled(true);
    EXPECT_TRUE(path.m5Applied());
    EXPECT_EQ(path.m5Status(), M5PathStatus::Unavailable);
    EXPECT_EQ(path.m5LatencySamples(), declaredLatency);
    path.setM5ProjectSample(2 * frames);
    path.process(std::span(&track, 1), output.data(), frames, 1.0F, {}, {});
    EXPECT_EQ(source.reads, 2U);
    EXPECT_EQ(path.m5Status(), M5PathStatus::Unavailable);
    const auto toggled = compareM4();
    std::cout << "W05 healthy-gate block=[0,32) result=" << static_cast<int>(M5PathStatus::Disabled)
              << " declaredLatency=47 effectiveLatency=0 frames=" << frames
              << " interleavedSamples=" << output.size() << " referencePeak=" << gated[0]
              << " candidatePeak=" << gated[1] << " maxAbs=" << gated[2]
              << " nonFinite=" << gated[3] << " preparedReads=0\n"
              << "W05 failed block=[32,64) result=" << static_cast<int>(M5PathStatus::Unavailable)
              << " declaredLatency=47 effectiveLatency=0 frames=" << frames
              << " interleavedSamples=" << output.size() << " referencePeak=" << failed[0]
              << " candidatePeak=" << failed[1] << " maxAbs=" << failed[2]
              << " nonFinite=" << failed[3] << " preparedReads=2\n"
              << "W05 toggled-latch block=[64,96) result="
              << static_cast<int>(M5PathStatus::Unavailable)
              << " declaredLatency=47 effectiveLatency=0 frames=" << frames
              << " interleavedSamples=" << output.size() << " referencePeak=" << toggled[0]
              << " candidatePeak=" << toggled[1] << " maxAbs=" << toggled[2]
              << " nonFinite=" << toggled[3] << " preparedReads=" << source.reads << '\n';
}

TEST(M5SignalPathTest, InvalidCoordinateDoesNotLatchResourceFallback) {
    constexpr std::size_t frames = 64;
    constexpr auto maxFrame = std::numeric_limits<std::int64_t>::max();
    std::array<float, 2 * 512> pcm{}, keysPcm{};
    for (std::size_t i = 0; i < pcm.size(); ++i) {
        pcm[i] = static_cast<float>(i % 23) * 0.03F - 0.32F;
        keysPcm[i] = static_cast<float>(0.2 * std::sin(i * 0.051));
    }
    IndexedPcm source{pcm}, referenceSource{pcm};
    dsp::SignalPath candidate, reference;
    candidate.prepare(48000);
    reference.prepare(48000);
    ASSERT_TRUE(candidate.configureM5(activeConfig(source, 48000, false, true)));
    ASSERT_TRUE(reference.configureM5(activeConfig(referenceSource, 48000, false, true)));
    dsp::SignalPathTrack track{.data = pcm.data(),
                               .numFrames = frames,
                               .role = dsp::TrackRole::Bass,
                               .sourceTrackIndex = 3,
                               .reverbSend = 0.5F};
    // A Keys preset cut makes the smoothed style amount audible through the
    // SmartReverb return and observable through styleAmount().
    dsp::SignalPathTrack keys{.data = keysPcm.data(),
                              .numFrames = frames,
                              .role = dsp::TrackRole::Keys,
                              .reverbSend = 0.5F};
    keys.staticCarveBands[0] = {.frequencyHz = 1200.0F, .gainDb = -9.0F, .q = 2.0F};
    keys.staticCarveBandCount = 1;
    const std::array tracks{track, keys};
    dsp::SmartReverbParams reverb{};
    reverb.enabled = true;
    reverb.masterReverb.enabled = true;
    std::array<float, 2 * frames> tap{}, referenceTap{}, actual{}, expected{};
    candidate.setTapBuffer(tap.data(), 3);
    reference.setTapBuffer(referenceTap.data(), 3);
    const auto compareValid = [&](std::int64_t start, std::size_t reads, float intensity = 1.0F) {
        candidate.setM5ProjectSample(start);
        reference.setM5ProjectSample(start);
        candidate.process(tracks, actual.data(), frames, 1.0F, {}, reverb, intensity, false);
        reference.process(tracks, expected.data(), frames, 1.0F, {}, reverb, intensity, false);
        float candidatePeak = 0.0F, referencePeak = 0.0F, maxAbs = 0.0F;
        std::size_t nonFinite = 0;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            candidatePeak = std::max(candidatePeak, std::abs(actual[i]));
            referencePeak = std::max(referencePeak, std::abs(expected[i]));
            maxAbs = std::max(maxAbs, std::abs(actual[i] - expected[i]));
            nonFinite += !std::isfinite(actual[i]) || !std::isfinite(expected[i]);
        }
        EXPECT_EQ(candidate.m5Status(), M5PathStatus::Ready);
        EXPECT_EQ(source.reads, reads);
        EXPECT_EQ(referenceSource.reads, reads);
        EXPECT_EQ(source.lastSample, start);
        EXPECT_EQ(candidate.m5LatencySamples(), 47);
        EXPECT_EQ(nonFinite, 0U);
        EXPECT_GT(referencePeak, 1.0e-3F);
        EXPECT_LE(maxAbs, 2.0e-6F);
        EXPECT_FLOAT_EQ(candidate.styleAmount(), reference.styleAmount());
        EXPECT_EQ(candidate.tappedFrames(), frames);
        EXPECT_EQ(reference.tappedFrames(), frames);
        for (std::size_t i = 0; i < tap.size(); ++i)
            EXPECT_FLOAT_EQ(tap[i], referenceTap[i]) << i;
        std::cout << "R1 valid start=" << start << " reads=" << source.reads
                  << " status=" << static_cast<int>(candidate.m5Status())
                  << " declaredLatency=" << candidate.m5LatencySamples()
                  << " candidatePeak=" << candidatePeak << " referencePeak=" << referencePeak
                  << " maxAbs=" << maxAbs << " nonFinite=" << nonFinite
                  << " style=" << candidate.styleAmount() << " tapped=" << candidate.tappedFrames()
                  << '\n';
    };
    compareValid(0, 1);
    // The independent uninterrupted reference never sees these calls.
    for (const auto malformed : {maxFrame, maxFrame - 63, std::int64_t{-1}}) {
        SCOPED_TRACE(malformed);
        const auto tapSnapshot = tap;
        const auto styleSnapshot = candidate.styleAmount();
        candidate.setM5ProjectSample(malformed);
        actual.fill(1.0F);
        candidate.process(tracks, actual.data(), frames, 1.0F, {}, reverb, 0.0F, true);
        EXPECT_EQ(0, std::count_if(actual.begin(), actual.end(), [](float v) { return v != 0; }));
        EXPECT_EQ(source.reads, 1U);
        EXPECT_EQ(candidate.m5Status(), M5PathStatus::Ready);
        EXPECT_EQ(candidate.m5LatencySamples(), 47);
        // A rejected call leaves every observable state untouched.
        EXPECT_EQ(tap, tapSnapshot);
        EXPECT_EQ(candidate.tappedFrames(), frames);
        EXPECT_FLOAT_EQ(candidate.styleAmount(), styleSnapshot);
        std::cout << "R1 malformed start=" << malformed << " reads=" << source.reads
                  << " status=" << static_cast<int>(candidate.m5Status())
                  << " declaredLatency=" << candidate.m5LatencySamples()
                  << " style=" << candidate.styleAmount() << " tapped=" << candidate.tappedFrames()
                  << '\n';
    }
    // No project interval was consumed: the coordinate is still the last
    // malformed -1, so a second call without resetting is rejected again. A
    // consumed interval would have advanced it to frames-1 and this call would
    // be accepted.
    actual.fill(1.0F);
    candidate.process(tracks, actual.data(), frames, 1.0F, {}, reverb, 0.0F, true);
    EXPECT_EQ(0, std::count_if(actual.begin(), actual.end(), [](float v) { return v != 0; }));
    EXPECT_EQ(source.reads, 1U);
    EXPECT_EQ(candidate.m5Status(), M5PathStatus::Ready);

    compareValid(frames, 2);
    // The next accepted block continues the reference after the rejected
    // calls. Intensity 0.25 starts a style ramp in both graphs: had a rejected
    // call advanced the smoothing, the carved/reverb return would differ.
    compareValid(2 * frames, 3, 0.25F);
    compareValid(3 * frames, 4, 0.0F);
}

TEST(M5SignalPathTest, PreparedRangeBoundariesAreAtomicAndLatchSuppressesFurtherReads) {
    constexpr std::size_t frames = 32;
    constexpr std::int64_t renderStart = 64;
    constexpr std::int64_t renderEnd = 192;
    std::array<float, 2 * 256> liveBass{}, preparedBass{};
    for (std::size_t frame = 0; frame < 256; ++frame) {
        const auto phase = static_cast<float>(frame % 29) / 29.0F;
        liveBass[2 * frame] = 0.11F + 0.23F * phase;
        liveBass[2 * frame + 1] = -0.19F + 0.17F * phase;
        preparedBass[2 * frame] = -0.25F + 0.13F * phase;
        preparedBass[2 * frame + 1] = 0.22F - 0.08F * phase;
    }

    struct Scenario {
        const char *name;
        std::int64_t start;
        M5PathStatus result;
        std::size_t reads;
    };
    constexpr std::array scenarios{
        Scenario{"contained", 64, M5PathStatus::Ready, 1},
        Scenario{"ends-at-exclusive-end", 160, M5PathStatus::Ready, 1},
        Scenario{"starts-at-exclusive-end", 192, M5PathStatus::Missing, 0},
        Scenario{"crosses-exclusive-end", 176, M5PathStatus::Missing, 0},
        Scenario{"before-render-start", 32, M5PathStatus::Missing, 0},
    };
    for (const auto &scenario : scenarios) {
        SCOPED_TRACE(scenario.name);
        IndexedPcm source{preparedBass};
        auto config = activeConfig(source, 48000, false, true);
        config.tunedBass.startSample = renderStart;
        config.tunedBass.endSample = renderEnd;
        config.glue.mix = 0.65;
        dsp::SignalPath candidate, m4Reference;
        candidate.prepare(48000);
        m4Reference.prepare(48000);
        ASSERT_TRUE(candidate.configureM5(config));
        const dsp::SignalPathTrack track{.data = liveBass.data() + 2 * scenario.start,
                                         .numFrames = frames,
                                         .role = dsp::TrackRole::Bass};
        std::array<float, 2 * frames> actual{}, expected{};
        m4Reference.process(std::span(&track, 1), expected.data(), frames, 1.0F, {}, {});
        candidate.setM5ProjectSample(scenario.start);
        candidate.process(std::span(&track, 1), actual.data(), frames, 1.0F, {}, {});
        EXPECT_EQ(candidate.m5Status(), scenario.result);
        EXPECT_EQ(source.reads, scenario.reads);
        float referencePeak = 0.0F, candidatePeak = 0.0F, maxAbs = 0.0F;
        std::size_t nonFinite = 0;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            if (!std::isfinite(actual[i]) || !std::isfinite(expected[i]))
                ++nonFinite;
            referencePeak = std::max(referencePeak, std::abs(expected[i]));
            candidatePeak = std::max(candidatePeak, std::abs(actual[i]));
            maxAbs = std::max(maxAbs, std::abs(actual[i] - expected[i]));
        }
        const auto effective = scenario.result == M5PathStatus::Ready ? 47 : 0;
        std::cout << "W06 scenario=" << scenario.name << " block=[" << scenario.start << ','
                  << scenario.start + static_cast<std::int64_t>(frames)
                  << ") result=" << static_cast<int>(scenario.result)
                  << " declaredLatency=47 effectiveLatency=" << effective << " frames=" << frames
                  << " interleavedSamples=" << actual.size() << " referencePeak=" << referencePeak
                  << " candidatePeak=" << candidatePeak << " maxAbs=" << maxAbs
                  << " nonFinite=" << nonFinite << " preparedReads=" << source.reads << '\n';
        EXPECT_EQ(nonFinite, 0U);
        EXPECT_GT(referencePeak, 1.0e-3F);
        if (scenario.result != M5PathStatus::Ready)
            EXPECT_LE(maxAbs, 2.0e-6F);
        else
            EXPECT_GT(maxAbs, 1.0e-3F);
    }

    IndexedPcm source{preparedBass};
    auto config = activeConfig(source, 48000, false, true);
    config.tunedBass.startSample = renderStart;
    config.tunedBass.endSample = renderEnd;
    config.glue.mix = 0.65;
    dsp::SignalPath candidate, m4Reference;
    candidate.prepare(48000);
    m4Reference.prepare(48000);
    ASSERT_TRUE(candidate.configureM5(config));
    std::array<float, 2 * frames> actual{}, expected{};
    struct Metrics {
        float referencePeak = 0.0F;
        float candidatePeak = 0.0F;
        float maxAbs = 0.0F;
        std::size_t nonFinite = 0;
    };
    const auto process = [&](std::int64_t start) {
        const dsp::SignalPathTrack track{
            .data = liveBass.data() + 2 * start, .numFrames = frames, .role = dsp::TrackRole::Bass};
        m4Reference.process(std::span(&track, 1), expected.data(), frames, 1.0F, {}, {});
        candidate.setM5ProjectSample(start);
        candidate.process(std::span(&track, 1), actual.data(), frames, 1.0F, {}, {});
        Metrics metrics;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            metrics.referencePeak = std::max(metrics.referencePeak, std::abs(expected[i]));
            metrics.candidatePeak = std::max(metrics.candidatePeak, std::abs(actual[i]));
            metrics.maxAbs = std::max(metrics.maxAbs, std::abs(actual[i] - expected[i]));
            metrics.nonFinite += !std::isfinite(actual[i]) || !std::isfinite(expected[i]);
        }
        EXPECT_EQ(metrics.nonFinite, 0U);
        return metrics;
    };
    EXPECT_GT(process(renderStart).maxAbs, 1.0e-3F);
    ASSERT_EQ(source.reads, 1U);
    const auto crossing = process(renderEnd - frames / 2);
    EXPECT_EQ(candidate.m5Status(), M5PathStatus::Missing);
    EXPECT_GT(crossing.referencePeak, 1.0e-3F);
    EXPECT_LE(crossing.maxAbs, 2.0e-6F);
    EXPECT_EQ(source.reads, 1U);
    const auto returned = process(renderStart + frames);
    EXPECT_EQ(candidate.m5Status(), M5PathStatus::Missing);
    EXPECT_GT(returned.referencePeak, 1.0e-3F);
    EXPECT_LE(returned.maxAbs, 2.0e-6F);
    EXPECT_EQ(source.reads, 1U);
    std::cout << "W06 sticky-range failure=[176,208) return=[96,128) result="
              << static_cast<int>(M5PathStatus::Missing)
              << " declaredLatency=47 effectiveLatency=0 frames=" << frames
              << " interleavedSamples=" << actual.size()
              << " referencePeak=" << returned.referencePeak
              << " candidatePeak=" << returned.candidatePeak << " maxAbs=" << returned.maxAbs
              << " nonFinite=" << returned.nonFinite << " preparedReads=" << source.reads << '\n';
}

TEST(M5SignalPathTest, ActiveSignalPathPhysicallyAlignsParallelImpulseAtBothRates) {
    constexpr std::size_t frames = 128;
    for (const auto rate : {44100, 48000}) {
        std::array<float, frames * 2> prepared{};
        prepared[0] = 1.0F;
        prepared[1] = 1.0F;
        IndexedPcm source{prepared};
        dsp::SignalPath path;
        path.prepare(rate);
        ASSERT_TRUE(path.configureM5(activeConfig(source, rate, true, false)));
        ASSERT_EQ(path.m5LatencySamples(), rate == 44100 ? 11 : 12);

        std::array<float, frames * 2> riff{};
        riff[0] = 1.0F;
        riff[1] = 1.0F;
        std::array<dsp::SignalPathTrack, 2> tracks{};
        tracks[0].data = riff.data();
        tracks[0].numFrames = frames;
        tracks[0].trackIndex = 0;
        tracks[0].trackId = 1;
        tracks[0].role = dsp::TrackRole::Keys;
        tracks[0].m5KeysRole = dsp::M5KeysRole::Riff;
        tracks[1].data = riff.data();
        tracks[1].numFrames = frames;
        tracks[1].trackIndex = 1;
        tracks[1].trackId = 2;
        tracks[1].role = dsp::TrackRole::Keys;
        tracks[1].m5KeysRole = dsp::M5KeysRole::Bass;
        std::array<float, frames * 2> output{};
        dsp::MasterLimiterParams limiter{};
        dsp::SmartReverbParams reverb{};
        path.process(tracks, output.data(), frames, 1.0F, limiter, reverb);

        const auto delay = static_cast<std::size_t>(rate == 44100 ? 11 : 12);
        for (std::size_t i = 0; i < delay; ++i)
            EXPECT_FLOAT_EQ(output[2 * i], 0.0F) << "rate " << rate << " frame " << i;
        EXPECT_GT(output[2 * delay], 0.1F) << "rate " << rate;
        EXPECT_EQ(output[2 * delay], output[2 * delay + 1]);
    }
}

TEST(M5SignalPathTest, ActiveSignalPathGlueAddsPhysicalDelayAfterParallelSum) {
    constexpr std::size_t frames = 128;
    std::array<float, frames * 2> prepared{};
    IndexedPcm source{prepared};
    dsp::SignalPath path;
    path.prepare(48000.0);
    auto config = activeConfig(source, 48000, false, true);
    // Zero wet mix keeps the accepted nonlinear Glue topology prepared while
    // making the physical integer PDC reference exact and unambiguous.
    config.glue.mix = 0.0;
    ASSERT_TRUE(path.configureM5(config));
    ASSERT_EQ(path.m5LatencySamples(), 47);

    std::array<float, frames * 2> riff{};
    riff[0] = 1.0F;
    riff[1] = 1.0F;
    dsp::SignalPathTrack track{};
    track.data = riff.data();
    track.numFrames = frames;
    track.trackIndex = 0;
    track.trackId = 1;
    track.role = dsp::TrackRole::Keys;
    track.m5KeysRole = dsp::M5KeysRole::Riff;
    std::array<float, frames * 2> output{};
    dsp::MasterLimiterParams limiter{};
    dsp::SmartReverbParams reverb{};
    path.process(std::span<const dsp::SignalPathTrack>(&track, 1), output.data(), frames, 1.0F,
                 limiter, reverb);

    for (std::size_t i = 0; i < 47; ++i)
        EXPECT_FLOAT_EQ(output[2 * i], 0.0F) << "frame " << i;
    EXPECT_FLOAT_EQ(output[2 * 47], std::sqrt(0.5F));
    EXPECT_FLOAT_EQ(output[2 * 47 + 1], std::sqrt(0.5F));
}

TEST(M5SignalPathTest, ActiveSignalPathPhysicallyAlignsSerialPdcAtBothRates) {
    constexpr std::size_t frames = 128;
    for (const auto rate : {44100, 48000}) {
        std::array<float, frames * 2> prepared{};
        IndexedPcm source{prepared};
        dsp::SignalPath path;
        path.prepare(rate);
        auto config = activeConfig(source, rate, true, true);
        config.microDetune.amplitudeMs = 0.0;
        config.glue.mix = 0.0;
        ASSERT_TRUE(path.configureM5(config));

        std::array<float, frames * 2> riff{};
        riff[0] = 1.0F;
        riff[1] = 1.0F;
        dsp::SignalPathTrack track{};
        track.data = riff.data();
        track.numFrames = frames;
        track.trackIndex = 0;
        track.trackId = 1;
        track.role = dsp::TrackRole::Keys;
        track.m5KeysRole = dsp::M5KeysRole::Riff;
        std::array<float, frames * 2> output{};
        dsp::MasterLimiterParams limiter{};
        dsp::SmartReverbParams reverb{};
        path.process(std::span<const dsp::SignalPathTrack>(&track, 1), output.data(), frames, 1.0F,
                     limiter, reverb);

        const auto delay = static_cast<std::size_t>(rate == 44100 ? 58 : 59);
        for (std::size_t i = 0; i < delay; ++i)
            EXPECT_FLOAT_EQ(output[2 * i], 0.0F) << "rate " << rate << " frame " << i;
        EXPECT_FLOAT_EQ(output[2 * delay], std::sqrt(0.5F)) << "rate " << rate;
        EXPECT_FLOAT_EQ(output[2 * delay + 1], std::sqrt(0.5F)) << "rate " << rate;
    }
}

TEST(M5SignalPathTest, OrdinaryReverbReturnSharesMicroDetuneCompensation) {
    constexpr std::size_t frames = 2048;
    constexpr float centered = 0.70710678F;
    for (const int rate : {44100, 48000}) {
        SCOPED_TRACE(rate);
        std::array<float, frames * 2> bass{}, other{}, wet{}, output{};
        other[0] = 0.5F;
        other[1] = -0.125F;
        IndexedPcm source{bass};
        dsp::SignalPath path;
        path.prepare(rate);
        ASSERT_TRUE(path.configureM5(activeConfig(source, rate, true, false)));
        const dsp::SignalPathTrack track{
            .data = other.data(), .numFrames = frames, .reverbSend = 0.75F};
        dsp::SmartReverbParams params{};
        params.masterReverb.enabled = true;
        dsp::StereoReverb reference;
        reference.prepare(rate);
        reference.setParams(params.masterReverb);
        wet[0] = other[0] * 0.75F * centered;
        wet[1] = other[1] * 0.75F * centered;
        reference.processWetStereoInPlace(wet.data(), frames);

        const auto delay = static_cast<std::size_t>(rate == 44100 ? 11 : 12);
        for (int run = 0; run < 2; ++run) {
            path.process(std::span(&track, 1), output.data(), frames, 1.0F, {}, params);
            ASSERT_EQ(source.reads, static_cast<std::size_t>(run + 1));
            float maxError = 0.0F;
            for (std::size_t i = 0; i < output.size(); ++i) {
                const auto shifted = i >= 2 * delay ? i - 2 * delay : output.size();
                const float expected =
                    shifted < wet.size() ? other[shifted] * centered + wet[shifted] : 0.0F;
                ASSERT_TRUE(std::isfinite(output[i]));
                maxError = std::max(maxError, std::abs(output[i] - expected));
            }
            EXPECT_LE(maxError, 2e-6F);
            path.reset();
        }
    }
}

TEST(M5SignalPathTest, KeysTailReplacesOnlyKeysSendAndUnavailableTailPreservesBothSends) {
    constexpr std::size_t frames = 2048;
    constexpr float centered = 0.70710678F;
    std::array<float, frames * 2> bass{}, keys{}, other{}, tail{}, wet{}, output{};
    keys[0] = keys[1] = 0.5F;
    other[0] = other[1] = 0.25F;
    tail[6] = 0.125F;
    IndexedPcm bassSource{bass}, tailSource{tail};
    auto config = activeConfig(bassSource, 48000, false, false);
    config.keysTailEnabled = true;
    config.keysTail = config.tunedBass;
    config.keysTail.context = &tailSource;
    const std::array tracks{
        dsp::SignalPathTrack{.data = keys.data(),
                             .numFrames = frames,
                             .role = dsp::TrackRole::Keys,
                             .reverbSend = 1.0F},
        dsp::SignalPathTrack{.data = other.data(), .numFrames = frames, .reverbSend = 1.0F}};
    dsp::SmartReverbParams params{};
    params.masterReverb.enabled = true;

    for (const auto status : {M5PathStatus::Ready, M5PathStatus::Stale, M5PathStatus::Missing}) {
        SCOPED_TRACE(static_cast<int>(status));
        const bool ready = status == M5PathStatus::Ready;
        config.keysTail.expectedIdentity = status == M5PathStatus::Stale ? 2 : 1;
        config.keysTail.read = status == M5PathStatus::Missing ? nullptr : indexedPcm;
        dsp::SignalPath path;
        path.prepare(48000);
        ASSERT_TRUE(path.configureM5(config));
        EXPECT_EQ(path.m5Status(), status);
        EXPECT_EQ(path.m5Applied(), ready);
        path.process(tracks, output.data(), frames, 1.0F, {}, params);
        EXPECT_EQ(tailSource.reads, 1U);
        dsp::StereoReverb reference;
        reference.prepare(48000);
        reference.setParams(params.masterReverb);
        wet.fill(0.0F);
        wet[0] = wet[1] = (ready ? 0.25F : 0.75F) * centered;
        reference.processWetStereoInPlace(wet.data(), frames);
        float maxError = 0.0F;
        for (std::size_t i = 0; i < output.size(); ++i) {
            const float expected =
                (keys[i] + other[i]) * centered + wet[i] + (ready ? tail[i] : 0.0F);
            ASSERT_TRUE(std::isfinite(output[i]));
            maxError = std::max(maxError, std::abs(output[i] - expected));
        }
        EXPECT_LE(maxError, 2e-6F);
    }
}

TEST(M5SignalPathTest, ActiveSignalPathUsesCurrentPrePanVocalKeyAndExcludesMutedOrSoloedOutVocal) {
    constexpr std::size_t frames = 32;
    std::array<float, frames * 2> prepared{}, vocal{}, output{};
    IndexedPcm source{prepared};
    dsp::SignalPath path;
    path.prepare(48000);
    ASSERT_TRUE(path.configureM5(activeConfig(source, 48000, false, false)));
    std::array tracks{dsp::SignalPathTrack{
                          .data = vocal.data(), .numFrames = frames, .role = dsp::TrackRole::Vocal},
                      dsp::SignalPathTrack{.data = nullptr, .numFrames = frames}};
    tracks[0].mix.gain = 0.5F;
    tracks[0].mix.pan = -1.0F;
    for (int block = 0; block < 4; ++block) {
        vocal.fill(0.25F * static_cast<float>(block + 1));
        tracks[0].mix.muted = block == 1;
        tracks[1].mix.solo = block == 3;
        path.setM5ProjectSample(0);
        path.process(tracks, output.data(), frames, 1.0F, {}, {});
        const auto key = path.lastDryVocalKey();
        ASSERT_EQ(key.size(), vocal.size());
        EXPECT_EQ(source.reads, static_cast<std::size_t>(block + 1));
        for (const float value : key)
            EXPECT_FLOAT_EQ(value, block % 2 == 0 ? vocal[0] * 0.5F : 0.0F);
    }
}

void checkHarmonicReturns(bool justIntonation) {
    using namespace dsp::m5;
    constexpr int rate = 48000;
    constexpr std::int64_t start = 8192, end = start + 8192, hop = 512;
    // Harmonic context uses an exclusive source end, unlike modulation.
    constexpr std::int64_t harmonyEnd = end + 1;
    constexpr std::uint64_t revision = 7;
    const auto harmonicRevision = justIntonation ? revision + 1 : revision;
    const double measuredResidual = justIntonation ? 17.0 : 0.0;
    std::vector<ModulationFrame> vocalFrames;
    std::vector<HarmonicContextFrame> harmonyFrames;
    for (std::int64_t sample = 2048; sample <= end; sample += hop) {
        ModulationFrame frame{};
        frame.frameIndex = sample;
        frame.revision = revision;
        frame.validFlags = ModulationFrame::ValidPitch | ModulationFrame::ValidEnvelope;
        frame.voiced = true;
        frame.freqHz = justIntonation
                           ? static_cast<float>(261.6255653006 * std::exp2(measuredResidual / 1200))
                           : 261.6256F;
        frame.centsDeviation = justIntonation ? -25.0F : 0.0F;
        frame.midiNote = 60;
        frame.pitchConfidence = 1.0F;
        frame.vocalEnvelope = 0.6F;
        vocalFrames.push_back(frame);
        if (sample >= start) {
            HarmonicContextFrame harmony{};
            harmony.frameIndex = sample;
            harmony.revision = harmonicRevision;
            harmony.validFlags =
                HarmonicContextFrame::ValidBass | HarmonicContextFrame::ValidActiveNotes;
            harmony.bassMidiNote = 48;
            harmony.activeNoteCount = 1;
            harmony.activeNotes[0] = {48, 1.0F, start, harmonyEnd};
            harmonyFrames.push_back(harmony);
        }
    }
    const auto modulation =
        ModulationTimeline::fromFrames({.revision = revision, .sourceLength = end}, vocalFrames);
    const auto harmony =
        HarmonicContextTimeline::create({.sourceLength = harmonyEnd, .revision = harmonicRevision},
                                        std::vector<HarmonicContextFrame>(harmonyFrames));
    ASSERT_TRUE(modulation.valid());
    ASSERT_TRUE(harmony.has_value());
    const InMemoryModulationProvider modulationProvider(modulation);
    const InMemoryHarmonicProvider harmonyProvider(*harmony);

    M5SignalPathConfig config{};
    config.enabled = true;
    config.requireTunedBass = false;
    config.projectSample = start;
    config.modulationRevision = revision;
    config.harmonicRevision = harmonicRevision;
    config.modulation = &modulationProvider;
    config.harmonic = &harmonyProvider;
    config.resonator.enabled = config.ghost.enabled = true;
    config.ghostSelector.justIntonation = justIntonation;
    config.microDetune = {.enabled = true, .amplitudeMs = 0.0};
    dsp::SignalPath path;
    path.prepare(rate);
    ASSERT_TRUE(path.configureM5(config));
    ASSERT_EQ(path.m5Status(), M5PathStatus::Ready);

    SympatheticResonator resonator;
    GhostHarmonySelector selector;
    GhostHarmony ghost;
    ASSERT_TRUE(resonator.prepare(config.resonator));
    ASSERT_TRUE(selector.prepare(config.ghostSelector));
    ASSERT_TRUE(ghost.prepare(config.ghost));
    resonator.setRevision(harmonicRevision);
    selector.setRevisions(revision, harmonicRevision);
    ghost.setRevision(revision);
    constexpr std::size_t frames = end - start, delay = 12, block = hop;
    std::vector<float> vocal(2 * frames), expected(vocal.size()), output(vocal.size());
    float resonatorPeak = 0.0F, ghostPeak = 0.0F;
    for (std::size_t i = 0; i < frames; ++i) {
        const auto sample = start + static_cast<std::int64_t>(i);
        vocal[2 * i] = static_cast<float>(0.4 * std::sin(i * 0.0685));
        vocal[2 * i + 1] = -0.5F * vocal[2 * i];
        if (i % hop == 0) {
            const auto &context = harmonyFrames[i / hop];
            const auto &key = vocalFrames[(sample - 2048) / hop];
            resonator.updateContext(context, sample);
            selector.updateVocal(key, sample, hop, {revision, 60, measuredResidual, true});
            selector.updateContext(context, sample, sample + hop);
        }
        float left = 0.0F, right = 0.0F;
        resonator.process(&vocal[2 * i], &vocal[2 * i + 1], &left, &right, 1);
        const float ghostSample = ghost.tick(selector.tick(sample));
        resonatorPeak = std::max(resonatorPeak, std::abs(left));
        ghostPeak = std::max(ghostPeak, std::abs(ghostSample));
        if (i + delay < frames) {
            expected[2 * (i + delay)] = vocal[2 * i] * std::sqrt(0.5F) + left + ghostSample;
            expected[2 * (i + delay) + 1] =
                vocal[2 * i + 1] * std::sqrt(0.5F) + right + ghostSample;
        }
    }
    ASSERT_GT(resonatorPeak, 2e-6F);
    ASSERT_GT(ghostPeak, 2e-6F);
    for (std::size_t i = 0; i < frames; i += block) {
        const dsp::SignalPathTrack track{
            .data = vocal.data() + 2 * i, .numFrames = block, .role = dsp::TrackRole::Vocal};
        path.process(std::span(&track, 1), output.data() + 2 * i, block, 1.0F, {}, {});
    }
    for (std::size_t i = 0; i < output.size(); ++i)
        ASSERT_NEAR(output[i], expected[i], 2e-6F) << "sample " << i;
}

TEST(M5SignalPathTest, HarmonicReturnsAreSummedOnceAndAlignedWithDryVocal) {
    ASSERT_NO_FATAL_FAILURE(checkHarmonicReturns(false));
}

TEST(M5SignalPathTest, GhostJiUsesFilteredVocalCenterWithIndependentHarmonicRevision) {
    ASSERT_NO_FATAL_FAILURE(checkHarmonicReturns(true));
}

// Control sources for the representable-endpoint witness. Frames are constant
// over a hop window, like a real timeline, and the grid is anchored to
// [origin] so the last accepted vocal hop ends exactly at INT64_MAX.
struct EndpointModulationProvider final : dsp::m5::ModulationControlProvider {
    std::uint64_t revision = 0;
    std::int64_t origin = 0;
    std::int32_t rate = 48000;
    mutable std::size_t lookups = 0;
    std::uint64_t identity() const noexcept override { return revision; }
    std::int64_t sourceRange() const noexcept override {
        return std::numeric_limits<std::int64_t>::max();
    }
    std::int32_t sampleRate() const noexcept override { return rate; }
    std::int32_t windowSize() const noexcept override { return 8192; }
    std::int32_t hopSize() const noexcept override { return 512; }
    std::uint64_t frameCount() const noexcept override { return 1; }
    dsp::m5::M5ControlStatus lookupAtSample(std::int64_t sample,
                                            dsp::m5::ModulationFrame &out) const noexcept override {
        ++lookups;
        out = dsp::m5::ModulationFrame::neutral();
        if (sample >= origin)
            return dsp::m5::M5ControlStatus::Neutral;
        const auto distance = origin - 1 - sample;
        const auto aligned = sample - (distance % 512 == 0 ? 0 : 512 - distance % 512);
        if (aligned < origin - 9728)
            return dsp::m5::M5ControlStatus::Neutral;
        out.frameIndex = aligned;
        out.revision = revision;
        out.validFlags =
            dsp::m5::ModulationFrame::ValidPitch | dsp::m5::ModulationFrame::ValidEnvelope;
        out.voiced = true;
        out.freqHz = 261.6256F;
        out.midiNote = 60;
        out.pitchConfidence = 1.0F;
        out.vocalEnvelope = 0.6F;
        return dsp::m5::M5ControlStatus::Valid;
    }
    dsp::m5::M5ControlStatus
    readFrameByIndex(std::uint64_t, dsp::m5::ModulationFrame &out) const noexcept override {
        out = dsp::m5::ModulationFrame::neutral();
        return dsp::m5::M5ControlStatus::Neutral;
    }
};

struct EndpointHarmonicProvider final : dsp::m5::HarmonicControlProvider {
    std::uint64_t revision = 0;
    std::int64_t origin = 0;
    std::int32_t rate = 48000;
    mutable std::size_t lookups = 0;
    std::uint64_t identity() const noexcept override { return revision; }
    std::int64_t sourceRange() const noexcept override {
        return std::numeric_limits<std::int64_t>::max();
    }
    std::int32_t sampleRate() const noexcept override { return rate; }
    std::int32_t windowSize() const noexcept override { return 8192; }
    std::int32_t hopSize() const noexcept override { return 512; }
    std::uint64_t frameCount() const noexcept override { return 1; }
    dsp::m5::M5ControlStatus
    lookupAtSample(std::int64_t sample,
                   dsp::m5::HarmonicContextFrame &out) const noexcept override {
        ++lookups;
        out = {};
        std::int64_t aligned = origin;
        if (sample < origin) {
            const auto distance = origin - sample;
            aligned = sample - (distance % 512 == 0 ? 0 : 512 - distance % 512);
            if (aligned < origin - 9728)
                return dsp::m5::M5ControlStatus::Neutral;
        }
        out.frameIndex = aligned;
        out.revision = revision;
        out.validFlags = dsp::m5::HarmonicContextFrame::ValidBass |
                         dsp::m5::HarmonicContextFrame::ValidActiveNotes |
                         dsp::m5::HarmonicContextFrame::ValidKey;
        out.bassMidiNote = 48;
        out.keyRoot = 0;
        out.scale = dsp::m5::Scale::Major;
        out.activeNoteCount = 1;
        out.activeNotes[0] = {48, 1.0F, 0, std::numeric_limits<std::int64_t>::max()};
        return dsp::m5::M5ControlStatus::Valid;
    }
    dsp::m5::M5ControlStatus
    readFrameByIndex(std::uint64_t, dsp::m5::HarmonicContextFrame &out) const noexcept override {
        out = {};
        return dsp::m5::M5ControlStatus::Neutral;
    }
};

// The harmonic validity interval must stay inside the representable project
// domain: with one hop left before INT64_MAX the effective hop is clamped, so
// the endpoint block keeps the accepted context instead of overflowing the
// exclusive end. The same relative sequence at ordinary coordinates is the
// independent reference: if the interval wrapped, the selector would withdraw
// at the endpoint and the primed ghost harmony would release, which this
// sample-exact comparison rejects.
TEST(M5SignalPathTest, HarmonicValidityClampsAtRepresentableProjectEndpoint) {
    using namespace dsp::m5;
    constexpr int rate = 48000;
    constexpr std::int64_t maxSample = std::numeric_limits<std::int64_t>::max();
    constexpr std::uint64_t revision = 7;
    constexpr std::size_t block = 512;
    constexpr std::size_t primeBlocks = 19;
    constexpr std::size_t primeFrames = primeBlocks * block;
    constexpr std::size_t tailFrames = 511; // [origin, INT64_MAX)
    constexpr std::size_t totalFrames = primeFrames + tailFrames;
    std::vector<float> vocal(2 * totalFrames);
    for (std::size_t i = 0; i < totalFrames; ++i) {
        vocal[2 * i] = static_cast<float>(0.4 * std::sin(i * 0.0685));
        vocal[2 * i + 1] = -0.5F * vocal[2 * i];
    }

    const auto run = [&](std::int64_t origin, bool ghostEnabled, std::vector<float> &output) {
        EndpointModulationProvider modulation;
        modulation.revision = revision;
        modulation.origin = origin;
        EndpointHarmonicProvider harmony;
        harmony.revision = revision;
        harmony.origin = origin;
        M5SignalPathConfig config{};
        config.enabled = true;
        config.requireTunedBass = false;
        config.projectSample = origin - static_cast<std::int64_t>(primeFrames);
        config.modulationRevision = config.harmonicRevision = revision;
        config.modulation = &modulation;
        config.harmonic = &harmony;
        config.resonator.enabled = true;
        config.ghost.enabled = ghostEnabled;
        config.microDetune = {.enabled = true, .amplitudeMs = 0.0};
        dsp::SignalPath path;
        path.prepare(rate);
        ASSERT_TRUE(path.configureM5(config));
        output.assign(2 * totalFrames, 0.0F);
        for (std::size_t b = 0; b < primeBlocks; ++b) {
            const dsp::SignalPathTrack track{.data = vocal.data() + 2 * b * block,
                                             .numFrames = block,
                                             .role = dsp::TrackRole::Vocal};
            path.process(std::span(&track, 1), output.data() + 2 * b * block, block, 1.0F, {}, {});
            ASSERT_EQ(path.m5Status(), M5PathStatus::Ready);
        }
        const dsp::SignalPathTrack tail{.data = vocal.data() + 2 * primeFrames,
                                        .numFrames = tailFrames,
                                        .role = dsp::TrackRole::Vocal};
        path.process(std::span(&tail, 1), output.data() + 2 * primeFrames, tailFrames, 1.0F, {},
                     {});
        EXPECT_TRUE(path.m5Applied());
        EXPECT_EQ(path.m5Status(), M5PathStatus::Ready);
        EXPECT_GT(modulation.lookups, 0U);
        EXPECT_GT(harmony.lookups, 0U);
        if (origin + static_cast<std::int64_t>(tailFrames) == maxSample) {
            // The block just processed ended exactly at INT64_MAX: the next one
            // is outside the project domain, so it is rejected before any lookup.
            const auto lookups = harmony.lookups;
            std::vector<float> dummy(2 * block);
            std::array<float, 2 * block> rejected{};
            rejected.fill(1.0F);
            const dsp::SignalPathTrack next{
                .data = dummy.data(), .numFrames = block, .role = dsp::TrackRole::Vocal};
            path.process(std::span(&next, 1), rejected.data(), block, 1.0F, {}, {});
            EXPECT_TRUE(std::all_of(rejected.begin(), rejected.end(),
                                    [](float value) { return value == 0.0F; }));
            EXPECT_EQ(harmony.lookups, lookups);
        }
    };

    std::vector<float> endpoint, reference, ghostBypassed;
    run(maxSample - 511, true, endpoint);
    run(10240, true, reference);
    run(maxSample - 511, false, ghostBypassed);

    float maxAbs = 0.0F, ghostContribution = 0.0F, peak = 0.0F;
    std::size_t nonFinite = 0;
    for (std::size_t i = 0; i < endpoint.size(); ++i) {
        maxAbs = std::max(maxAbs, std::abs(endpoint[i] - reference[i]));
        ghostContribution = std::max(ghostContribution, std::abs(endpoint[i] - ghostBypassed[i]));
        peak = std::max(peak, std::abs(reference[i]));
        nonFinite += !std::isfinite(endpoint[i]) || !std::isfinite(reference[i]);
    }
    EXPECT_EQ(nonFinite, 0U);
    EXPECT_GT(peak, 1.0e-3F);
    // The selector really produced harmony: bypassing the ghost output changes
    // the endpoint block.
    EXPECT_GT(ghostContribution, 2.0e-6F);
    EXPECT_LE(maxAbs, 2.0e-6F);
}

TEST(M5SignalPathTest, StoppedResetAndSeekClearPdcAndReadFromTheNewSample) {
    constexpr std::size_t block = 64;
    std::array<float, block * 4> pcm{};
    std::array<float, block * 2> output{};
    pcm[2 * (block - 1)] = 0.75F; // Pending in both delay stages when reset.
    pcm[2 * block + 1] = -0.375F;
    IndexedPcm source{pcm};
    dsp::SignalPath path;
    path.prepare(48000);
    auto config = activeConfig(source, 48000, true, true);
    config.glue.mix = 0.0;
    ASSERT_TRUE(path.configureM5(config));
    path.process({}, output.data(), block, 1.0F, {}, {});
    path.reset();
    path.setM5ProjectSample(block);
    path.process({}, output.data(), block, 1.0F, {}, {});
    ASSERT_EQ(source.reads, 2U);
    for (std::size_t i = 0; i < output.size(); ++i)
        EXPECT_FLOAT_EQ(output[i], i == 2 * 59 + 1 ? -0.375F : 0.0F) << i;
}

TEST(M5SignalPathTest, StoppedSeekAnchorsTremoloWithLatestCausalTempo) {
    using namespace dsp::m5;
    constexpr std::size_t block = 128;
    constexpr std::int64_t target = 2791; // Inside the frame at 2560.
    constexpr std::uint64_t revision = 7;
    const std::vector frames{ModulationFrame{.frameIndex = 2048,
                                             .revision = revision,
                                             .bpm = 90.0F,
                                             .validFlags = ModulationFrame::ValidTempo},
                             ModulationFrame{.frameIndex = 2560,
                                             .revision = revision,
                                             .bpm = 120.0F,
                                             .validFlags = ModulationFrame::ValidTempo}};
    const auto timeline =
        ModulationTimeline::fromFrames({.revision = revision, .sourceLength = 3000}, frames);
    ASSERT_TRUE(timeline.valid());
    const InMemoryModulationProvider provider(timeline);
    std::array<float, block * 2> input{}, output{};
    input.fill(0.5F);
    const std::array tracks{dsp::SignalPathTrack{.data = input.data(),
                                                 .numFrames = block,
                                                 .role = dsp::TrackRole::Keys,
                                                 .m5KeysRole = dsp::M5KeysRole::Riff}};
    dsp::SignalPath path;
    path.prepare(48000);
    M5SignalPathConfig config{};
    config.enabled = true;
    config.requireTunedBass = config.requireHarmonic = false;
    config.projectSample = frames.front().frameIndex;
    config.modulation = &provider;
    config.modulationRevision = revision;
    config.tremolo.enabled = true;
    ASSERT_TRUE(path.configureM5(config));
    path.process(tracks, output.data(), block, 1.0F, {}, {});
    path.reset();
    path.setM5ProjectSample(target);
    path.process(tracks, output.data(), block, 1.0F, {}, {});
    ASSERT_EQ(path.m5Status(), M5PathStatus::Ready);

    // Spec 019: absolute phase uses the target rate, while subsequent samples
    // integrate the cold rate ramp. Evaluate the gain law without Tremolo's LUTs.
    constexpr double sampleRate = 48000;
    constexpr double resetRate = 0.5;
    const double targetRate = frames.back().bpm / 60.0 * config.tremolo.division;
    double cycles = target * targetRate / sampleRate;
    for (std::size_t i = 0; i < block; ++i) {
        const auto elapsed = static_cast<double>(i + 1) / sampleRate;
        const auto depth = config.tremolo.depth * config.tremolo.strength * elapsed / 0.020;
        const auto gain = [&](double phase) {
            const auto modulation = (1.0 + std::sin(2.0 * std::numbers::pi * phase)) / 2.0;
            return 0.5 * std::sqrt(0.5) * std::pow(10.0, -1.5 * depth * modulation / 20.0);
        };
        ASSERT_NEAR(output[2 * i], gain(cycles), 2e-6) << i;
        ASSERT_NEAR(output[2 * i + 1], gain(cycles + config.tremolo.stereoPhaseDeg / 360.0), 2e-6)
            << i;
        cycles += (resetRate + (targetRate - resetRate) * elapsed / 0.100) / sampleRate;
    }
}

TEST(M5SignalPathTest, GlueProcessesTheSumOnceBeforeTheLimiter) {
    constexpr std::size_t frames = 256;
    std::array<float, frames * 2> bass{}, riff{}, other{}, output{}, expected{};
    std::array<float, frames> sum{};
    for (std::size_t i = 0; i < frames; ++i) {
        bass[2 * i] = bass[2 * i + 1] = i % 31 < 15 ? 0.48F : -0.48F;
        riff[2 * i] = riff[2 * i + 1] = 0.35F;
        other[2 * i] = other[2 * i + 1] = 0.25F;
        sum[i] = bass[2 * i] + (0.35F + 0.25F) * std::sqrt(0.5F);
    }
    IndexedPcm source{bass};
    dsp::SignalPath path;
    path.prepare(48000);
    auto config = activeConfig(source, 48000, false, true);
    config.glue.mix = 0.65;
    ASSERT_TRUE(path.configureM5(config));
    const std::array tracks{dsp::SignalPathTrack{.data = riff.data(),
                                                 .numFrames = frames,
                                                 .role = dsp::TrackRole::Keys},
                            dsp::SignalPathTrack{.data = other.data(), .numFrames = frames}};
    const dsp::MasterLimiterParams limit{.enabled = true, .ceilingDb = -6.0F};
    path.process(tracks, output.data(), frames, 1.0F, limit, {});
    ASSERT_EQ(source.reads, 1U);
    EXPECT_LT(path.lastMasterGainReductionDb(), 0.0F);

    const std::array controls{breath_glue_ref::GlueControls{.mix = 0.65}};
    const auto shaped = breath_glue_ref::glue(sum, 48000, controls);
    for (std::size_t i = 0; i < frames; ++i)
        expected[2 * i] = expected[2 * i + 1] = static_cast<float>(shaped[i]);
    dsp::MasterLimiter referenceLimiter;
    referenceLimiter.prepare(48000);
    referenceLimiter.setParams(limit);
    referenceLimiter.processStereoInPlace(expected.data(), frames);
    for (std::size_t i = 0; i < output.size(); ++i)
        ASSERT_NEAR(output[i], expected[i], 2e-6F) << "sample " << i;
}

TEST(M5SignalPathTest, ActiveSignalPathIsPartitionInvariantAcrossSupportedBlocks) {
    constexpr std::size_t totalFrames = 4096;
    std::array<float, totalFrames * 2> prepared{};
    std::array<float, totalFrames * 2> riff{};
    for (std::size_t i = 0; i < totalFrames; ++i) {
        const auto phase = static_cast<float>(i % 97) / 97.0F;
        prepared[2 * i] = 0.2F + 0.1F * phase;
        prepared[2 * i + 1] = -0.15F + 0.05F * phase;
        riff[2 * i] = -0.3F + 0.2F * phase;
        riff[2 * i + 1] = 0.25F - 0.1F * phase;
    }

    const auto render = [&](std::size_t partition) {
        IndexedPcm source{prepared};
        dsp::SignalPath path;
        path.prepare(48000.0);
        auto config = activeConfig(source, 48000, true, true);
        config.microDetune.amplitudeMs = 0.10;
        config.glue.mix = 0.65;
        if (!path.configureM5(config)) {
            ADD_FAILURE() << "active M5 configuration failed";
            return std::vector<float>{};
        }

        std::vector<float> output(totalFrames * 2, 0.0F);
        dsp::MasterLimiterParams limiter{};
        dsp::SmartReverbParams reverb{};
        for (std::size_t offset = 0; offset < totalFrames; offset += partition) {
            const auto block = std::min(partition, totalFrames - offset);
            dsp::SignalPathTrack track{};
            track.data = riff.data() + 2 * offset;
            track.numFrames = block;
            track.trackIndex = 0;
            track.trackId = 1;
            track.role = dsp::TrackRole::Keys;
            track.m5KeysRole = dsp::M5KeysRole::Riff;
            path.process(std::span<const dsp::SignalPathTrack>(&track, 1),
                         output.data() + 2 * offset, block, 1.0F, limiter, reverb);
        }
        EXPECT_EQ(source.reads, (totalFrames + partition - 1) / partition);
        return output;
    };

    const auto reference = render(1);
    ASSERT_EQ(reference.size(), totalFrames * 2);
    for (const auto partition :
         {std::size_t{1}, std::size_t{64}, std::size_t{128}, std::size_t{256}, std::size_t{511},
          std::size_t{512}, std::size_t{1024}, std::size_t{4096}}) {
        const auto actual = render(partition);
        ASSERT_EQ(actual.size(), reference.size());
        float maxAbs = 0.0F;
        double squared = 0.0;
        std::size_t firstMismatch = actual.size();
        std::size_t nanCount = 0;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            if (!std::isfinite(actual[i]) || !std::isfinite(reference[i])) {
                ++nanCount;
                firstMismatch = std::min(firstMismatch, i);
                continue;
            }
            const auto error = std::abs(actual[i] - reference[i]);
            maxAbs = std::max(maxAbs, error);
            squared += static_cast<double>(error) * error;
            if (firstMismatch == actual.size() && error > 2.0e-6F)
                firstMismatch = i;
        }
        std::ostringstream metrics;
        metrics << "samples=" << actual.size() << " reference_samples=" << reference.size()
                << " max_abs=" << maxAbs
                << " rms=" << std::sqrt(squared / static_cast<double>(actual.size()))
                << " first_mismatch=";
        if (firstMismatch == actual.size())
            metrics << "none";
        else
            metrics << firstMismatch;
        metrics << " non_finite=" << nanCount;
        RecordProperty("partition_" + std::to_string(partition), metrics.str());
        SCOPED_TRACE(metrics.str());
        EXPECT_EQ(nanCount, 0U);
        EXPECT_LE(maxAbs, 2.0e-6F) << "partition " << partition;
    }
}

} // namespace
