#include "dsp/m5/M5SignalPath.h"
#include "dsp/SignalPath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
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

TEST(M5SignalPathTest, DisabledTopologyHasNoLatencyAndDoesNotReadSources) {
    M5SignalPath path;
    M5SignalPathConfig config{};
    ASSERT_TRUE(path.prepare(config));
    EXPECT_EQ(path.status(), M5PathStatus::Disabled);
    EXPECT_EQ(path.latencySamples(), 0);
    EXPECT_EQ(path.preparedBytes(), sizeof(M5SignalPath));
}

TEST(M5SignalPathTest, MissingRequiredStreamsNeverProcessesPartialOutput) {
    M5SignalPath path;
    M5SignalPathConfig config{};
    config.enabled = true;
    config.requireModulation = false;
    config.requireHarmonic = false;
    config.requireTunedBass = true;
    ASSERT_TRUE(path.prepare(config));
    EXPECT_EQ(path.status(), M5PathStatus::Missing);
    std::array<float, 32> output{};
    output.fill(7.0F);
    std::array<float, 8> input{};
    EXPECT_NE(path.processInterleaved(input.data(), input.data(), input.data(), input.data(),
                                      input.data(), output.data(), output.data(), 8),
              M5PathStatus::Ready);
    for (const auto value : output)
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
        EXPECT_NEAR(sample, expected, 1.0e-6F);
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
        auto config = activeConfig(source, 48000, false, false);
        config.mirror.enabled = false;
        config.breath.enabled = false;
        config.tremolo.enabled = false;
        config.resonator.enabled = false;
        config.ghost.enabled = false;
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
        return output;
    };

    const auto reference = render(totalFrames);
    for (const auto partition :
         {std::size_t{1}, std::size_t{64}, std::size_t{128}, std::size_t{256}, std::size_t{511},
          std::size_t{512}, std::size_t{1024}, std::size_t{4096}}) {
        const auto actual = render(partition);
        float maxAbs = 0.0F;
        double squared = 0.0;
        std::size_t firstMismatch = actual.size();
        std::size_t nanCount = 0;
        for (std::size_t i = 0; i < actual.size(); ++i) {
            if (!std::isfinite(actual[i]))
                ++nanCount;
            const auto error = std::abs(actual[i] - reference[i]);
            maxAbs = std::max(maxAbs, error);
            squared += static_cast<double>(error) * error;
            if (firstMismatch == actual.size() && error > 2.0e-6F)
                firstMismatch = i;
        }
        RecordProperty("partition", static_cast<int>(partition));
        RecordProperty("sample_count", static_cast<int>(actual.size()));
        RecordProperty("max_abs", maxAbs);
        RecordProperty("rms", std::sqrt(squared / static_cast<double>(actual.size())));
        RecordProperty("first_mismatch", static_cast<int>(firstMismatch));
        RecordProperty("nan_count", static_cast<int>(nanCount));
        EXPECT_EQ(actual.size(), reference.size());
        EXPECT_EQ(nanCount, 0U);
        EXPECT_LE(maxAbs, 2.0e-6F) << "partition " << partition;
    }
}

} // namespace
