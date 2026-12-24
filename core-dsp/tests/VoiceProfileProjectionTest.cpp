#include "dsp/m5/VoiceProfileProjection.h"
#include "TemporaryPath.h"
#include "dsp/m5/M5SignalPath.h"
#include "dsp/m5/ModulationTimeline.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace dsp::m5;

constexpr auto kFlags =
    ModulationFrame::ValidPitch | ModulationFrame::ValidSpectral | ModulationFrame::ValidHnr;

VoiceProfile profile(VoiceProfileIdentity identity, float frequencyHz) {
    VoiceProfile result{};
    result.identity = identity;
    result.present = true;
    result.calibrated = true;
    result.totalFrameCount = 100;
    result.eligibleFrameCount = 100;
    result.mu = {0.0, 0.0, -2.0, 1.0};
    result.sigma = {0.25, 0.35, 0.3, 0.4};
    result.dynamicBandCount = 1;
    result.dynamicBands[0].frequencyHz = frequencyHz;
    result.dynamicBands[0].q = 1.0F;
    result.dynamicBands[0].thresholdDb = -40.0F;
    result.dynamicBands[0].ratio = 2.0F;
    result.dynamicBands[0].depthDb = -6.0F;
    return result;
}

ModulationFrame frame() {
    ModulationFrame result{};
    result.freqHz = 220.0F;
    result.spectralCentroidHz = 1000.0F;
    result.spectralFlatness = 0.01F;
    result.hnrDb = 10.0F;
    result.pitchConfidence = 0.9F;
    result.voiced = true;
    result.validFlags = kFlags;
    return result;
}

VoiceProfileProjectionConfig autoPolicy() {
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.revision = 17;
    config.hasChest = config.hasFalsetto = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.falsetto = profile(VoiceProfileIdentity::Falsetto, 1200.0F);
    config.falsetto.mu = {0.0, 2.0, -0.5, 0.0};
    config.chest.sourceRevision = config.falsetto.sourceRevision = 11;
    return config;
}

ModulationTimeline voicedTimeline(std::int64_t length, std::int64_t gap = -1) {
    ModulationTimeline::Config config{.revision = 23, .sourceLength = length};
    std::vector<ModulationFrame> frames(
        static_cast<std::size_t>(1 + (length - config.windowSize) / config.hopSize), frame());
    for (std::size_t i = 0; i < frames.size(); ++i) {
        auto &entry = frames[i];
        entry.revision = config.revision;
        entry.frameIndex = config.windowSize + static_cast<std::int64_t>(i) * config.hopSize;
        if (entry.frameIndex == gap)
            entry.validFlags = 0;
    }
    return ModulationTimeline::fromFrames(config, std::move(frames));
}

TEST(VoiceProfileProjectionTest, ColdLookupRestoresAutoAfterExactDwellInsideAHop) {
    using Label = RegisterEstimator::Result::Label;
    const auto config = autoPolicy();
    const auto timeline = voicedTimeline(10800);
    ASSERT_TRUE(timeline.valid());
    const TimelineReader reader(timeline);
    VoiceProfileProjection running;
    ASSERT_TRUE(running.prepare(config));
    for (std::int64_t sample = 0; sample < 9247; ++sample)
        running.process(nullptr, nullptr, reader.read(sample), sample);
    EXPECT_FALSE(running.process(nullptr, nullptr, reader.read(9247), 9247).profileApplied);
    EXPECT_TRUE(running.process(nullptr, nullptr, reader.read(9248), 9248).profileApplied);

    const auto prepared = VoiceProfileDecisionTimeline::build(config, timeline, 11, 23, 4096);
    ASSERT_TRUE(prepared);
    ASSERT_TRUE(prepared->at(9248).profileApplied);
    EXPECT_EQ(prepared->at(9248).registerResult.label, Label::Chest);
    EXPECT_EQ(prepared->at(9248).revision, 17U);
    const auto before = prepared->at(9247);
    EXPECT_EQ(before.sampleIndex, 9247);
    EXPECT_EQ(before.registerResult.label, Label::Unknown);
    EXPECT_TRUE(before.registerResult.valid);
    EXPECT_LT(before.registerResult.balance, 0.35);
    EXPECT_FALSE(before.profileApplied);
    EXPECT_FALSE(prepared->at(2047).registerResult.valid);
    EXPECT_TRUE(prepared->at(2048).registerResult.valid);
    EXPECT_FALSE(prepared->at(10800).profileApplied);
}

TEST(VoiceProfileProjectionTest, PagedAutoUsesAbsoluteSamplesAndRejectsMisalignedEvidence) {
    constexpr std::int64_t start = 1536, length = 10800, dwellEnd = start + 9248;
    const auto config = autoPolicy();
    const M5RenderIdentity identity{.sourceRevision = 11,
                                    .settingsRevision = config.revision,
                                    .startSample = start,
                                    .endSample = start + length,
                                    .modulation = 23};
    const auto reference = voicedTimeline(length);
    ASSERT_TRUE(reference.valid());
    dsp::test::UniqueTempDirectory cache("m5-voice-decisions");
    for (const bool wrongTimestamp : {false, true}) {
        auto store =
            M5TimelineStore::create(cache.path() / (wrongTimestamp ? "misaligned" : "valid"),
                                    {23, 48000, 2048, 512, length, 1, 2});
        for (std::size_t i = 0; i < reference.frameCount(); ++i) {
            auto evidence = reference.frame(i);
            evidence.frameIndex += start;
            if (wrongTimestamp && i == reference.frameCount() - 1)
                ++evidence.frameIndex;
            ASSERT_TRUE(store.append(evidence));
        }
        ASSERT_TRUE(store.finalize());
        const PagedModulationProvider features(store, start);
        const auto decisions =
            VoiceProfileDecisionTimeline::build(config, features, identity, 4096);
        if (wrongTimestamp) {
            EXPECT_FALSE(decisions);
            continue;
        }
        ASSERT_TRUE(decisions);
        EXPECT_TRUE(decisions->matches(identity));
        EXPECT_TRUE(decisions->at(dwellEnd).profileApplied);
        EXPECT_EQ(decisions->at(dwellEnd).registerResult.label,
                  RegisterEstimator::Result::Label::Chest);
        EXPECT_FALSE(decisions->at(dwellEnd - 1).profileApplied);
        EXPECT_FALSE(decisions->at(start - 1).profileApplied);
        EXPECT_FALSE(decisions->at(start + length).profileApplied);
        const std::atomic_bool cancelled{true};
        EXPECT_FALSE(
            VoiceProfileDecisionTimeline::build(config, features, identity, 4096, &cancelled));
    }
}

TEST(VoiceProfileProjectionTest, PreparedSectionsAndGapsMatchContinuousDecisionsAcrossPartitions) {
    using Label = RegisterEstimator::Result::Label;
    auto config = autoPolicy();
    config.sectionCount = 1;
    config.sections[0] = {9301, 9696, VoiceProfileIdentity::Falsetto};
    const auto timeline =
        voicedTimeline(25000, 16896); // First invalid sample is the dwell deadline.
    const auto prepared = VoiceProfileDecisionTimeline::build(config, timeline, 11, 23, 4096);
    ASSERT_TRUE(prepared);
    EXPECT_EQ(prepared->at(9300).effectiveProfile, VoiceProfileIdentity::Chest);
    EXPECT_TRUE(prepared->at(9300).profileApplied);
    EXPECT_EQ(prepared->at(9301).effectiveProfile, VoiceProfileIdentity::Falsetto);
    EXPECT_EQ(prepared->at(9695).effectiveProfile, VoiceProfileIdentity::Falsetto);
    EXPECT_FALSE(prepared->at(9696).profileApplied);
    EXPECT_EQ(prepared->at(16895).registerResult.label, Label::Unknown);
    EXPECT_FALSE(prepared->at(16896).registerResult.valid);
    EXPECT_EQ(prepared->at(24607).registerResult.label, Label::Unknown);
    EXPECT_EQ(prepared->at(24608).registerResult.label, Label::Chest);

    const TimelineReader reader(timeline);
    for (const int blockSize : {128, 257}) {
        VoiceProfileProjection reference;
        ASSERT_TRUE(reference.prepare(config));
        for (std::int64_t block = 0; block < timeline.sourceLength(); block += blockSize) {
            const auto end = std::min(block + blockSize, timeline.sourceLength());
            for (auto sample = block; sample < end; ++sample) {
                const auto expected =
                    reference.process(nullptr, nullptr, reader.read(sample), sample);
                const auto actual = prepared->at(sample);
                ASSERT_EQ(actual.profileApplied, expected.profileApplied) << sample;
                ASSERT_EQ(actual.effectiveProfile, expected.effectiveProfile) << sample;
                ASSERT_EQ(actual.registerResult.label, expected.registerResult.label) << sample;
                ASSERT_DOUBLE_EQ(actual.registerResult.balance, expected.registerResult.balance)
                    << sample;
            }
        }
    }
}

TEST(VoiceProfileProjectionTest,
     PreparedTimelineRejectsWrongFeaturesAndOverBudgetAndKeepsManualInSilence) {
    auto config = autoPolicy();
    const auto timeline = voicedTimeline(10800);
    EXPECT_FALSE(VoiceProfileDecisionTimeline::build(config, timeline, 11, 22, 4096));
    EXPECT_FALSE(VoiceProfileDecisionTimeline::build(config, ModulationTimeline{}, 11, 23, 4096));
    EXPECT_FALSE(VoiceProfileDecisionTimeline::build(config, timeline, 11, 23, 0));
    const auto prepared = VoiceProfileDecisionTimeline::build(config, timeline, 11, 23, 4096);
    ASSERT_TRUE(prepared);
    EXPECT_GT(prepared->storageBytes(), 0U);
    EXPECT_FALSE(VoiceProfileDecisionTimeline::build(config, timeline, 11, 23,
                                                     prepared->storageBytes() - 1));
    EXPECT_TRUE(
        VoiceProfileDecisionTimeline::build(config, timeline, 11, 23, prepared->storageBytes()));

    config.falsetto.sourceRevision = 10;
    const auto stale = VoiceProfileDecisionTimeline::build(config, timeline, 11, 23, 4096);
    ASSERT_TRUE(stale);
    EXPECT_FALSE(stale->at(9248).registerResult.valid);
    EXPECT_TRUE(stale->at(9248).usingBaseBands);
    EXPECT_FALSE(stale->at(9248).profileApplied);
    config.mode = RegisterEstimator::Mode::ManualFalsetto;
    const auto manual = VoiceProfileDecisionTimeline::build(config, timeline, 11, 23, 4096);
    ASSERT_TRUE(manual);
    EXPECT_EQ(manual->at(2047).effectiveProfile, VoiceProfileIdentity::Falsetto);
    EXPECT_TRUE(manual->at(2047).profileApplied);
    EXPECT_FALSE(manual->at(2047).registerResult.valid);
}

TEST(VoiceProfileProjectionTest, ManualSelectionIsSampleIndexedAndUsesPreparedProfileBands) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.mode = RegisterEstimator::Mode::ManualFalsetto;
    config.revision = 17;
    config.hasChest = true;
    config.hasFalsetto = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.falsetto = profile(VoiceProfileIdentity::Falsetto, 1200.0F);
    ASSERT_TRUE(projection.prepare(config));

    std::array<float, 1> left{1.0F};
    std::array<float, 1> right{1.0F};
    const auto observation = projection.process(left.data(), right.data(), frame(), 12345);

    EXPECT_EQ(observation.sampleIndex, 12345);
    EXPECT_EQ(observation.revision, 17u);
    EXPECT_EQ(observation.effectiveProfile, VoiceProfileIdentity::Falsetto);
    EXPECT_TRUE(observation.profileApplied);
    EXPECT_FALSE(observation.usingBaseBands);
    EXPECT_EQ(projection.lastObservation().sampleIndex, 12345);
}

TEST(VoiceProfileProjectionTest, MissingProfileFallsBackToBaseBandsWithoutChangingDecisionState) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.mode = RegisterEstimator::Mode::ManualFalsetto;
    config.revision = 9;
    config.hasChest = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.baseBandCount = 1;
    config.baseBands[0].frequencyHz = 800.0F;
    ASSERT_TRUE(projection.prepare(config));

    std::array<float, 1> left{0.0F};
    std::array<float, 1> right{0.0F};
    const auto observation = projection.process(left.data(), right.data(), frame(), 77);

    EXPECT_EQ(observation.sampleIndex, 77);
    EXPECT_EQ(observation.effectiveProfile, VoiceProfileIdentity::Chest);
    EXPECT_FALSE(observation.profileApplied);
    EXPECT_TRUE(observation.usingBaseBands);
}

TEST(VoiceProfileProjectionTest, DisabledProjectionLeavesAudioUntouchedAndStillRecordsIndex) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = false;
    ASSERT_TRUE(projection.prepare(config));

    std::array<float, 1> left{0.25F};
    std::array<float, 1> right{-0.5F};
    const auto observation = projection.process(left.data(), right.data(), frame(), 5);

    EXPECT_FLOAT_EQ(left[0], 0.25F);
    EXPECT_FLOAT_EQ(right[0], -0.5F);
    EXPECT_EQ(observation.sampleIndex, 5);
    EXPECT_EQ(observation.revision, 0u);
    EXPECT_FALSE(observation.profileApplied);
}

TEST(VoiceProfileProjectionTest, SelectedAudioMatchesIndependentEqAndDiffersFromBase) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.mode = RegisterEstimator::Mode::ManualChest;
    config.hasChest = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 1000.0F);
    ASSERT_TRUE(projection.prepare(config));
    dsp::DynamicBiquadEQ reference;
    reference.prepare(48000.0, 1);
    reference.setBands(config.chest.dynamicBands.data(), config.chest.dynamicBandCount);
    double difference = 0.0;
    for (int sample = 0; sample < 8192; ++sample) {
        const auto dry =
            static_cast<float>(0.5 * std::sin(2 * std::numbers::pi * 1000 * sample / 48000));
        float left = dry, right = dry;
        float expectedLeft = dry, expectedRight = dry;
        float *channels[]{&expectedLeft, &expectedRight};
        reference.process(channels, 2, 1);
        const auto observed = projection.process(&left, &right, frame(), sample);
        EXPECT_TRUE(observed.profileApplied);
        EXPECT_FLOAT_EQ(left, expectedLeft);
        EXPECT_FLOAT_EQ(right, expectedRight);
        difference += std::abs(left - dry);
    }
    EXPECT_GT(difference, 100.0);
}

TEST(VoiceProfileProjectionTest,
     RuntimeAndPreparedProjectionMatchAcrossZeroFedGapAndProfileTransition) {
    constexpr std::int64_t firstActivation = 9248;
    constexpr std::int64_t gapStart = 10240;
    constexpr std::int64_t nextActivation = gapStart + 512 + 7200;
    constexpr std::int64_t length = nextActivation + 512;
    const auto config = autoPolicy();
    const auto timeline = voicedTimeline(length, gapStart);
    ASSERT_TRUE(timeline.valid());
    const auto prepared = VoiceProfileDecisionTimeline::build(config, timeline, 11, 23, 4096);
    ASSERT_TRUE(prepared);
    EXPECT_FALSE(prepared->at(firstActivation - 1).profileApplied);
    EXPECT_TRUE(prepared->at(firstActivation).profileApplied);
    EXPECT_TRUE(prepared->at(gapStart - 1).profileApplied);
    EXPECT_FALSE(prepared->at(gapStart).registerResult.valid);
    EXPECT_FALSE(prepared->at(gapStart).profileApplied);
    EXPECT_FALSE(prepared->at(nextActivation - 1).profileApplied);
    EXPECT_TRUE(prepared->at(nextActivation).profileApplied);

    const TimelineReader reader(timeline);
    VoiceProfileProjection runtime;
    VoiceProfileProjection pinned;
    ASSERT_TRUE(runtime.prepare(config));
    ASSERT_TRUE(pinned.prepare(config));

    double maxDifference = 0.0;
    double transitionFingerprint = 0.0;
    for (std::int64_t sample = 0; sample < length; ++sample) {
        const float input =
            sample >= firstActivation - 1024 && sample < firstActivation
                ? static_cast<float>(0.5 * std::sin(2 * std::numbers::pi * 400 * sample / 48000))
                : 0.0F;
        float runtimeLeft = input;
        float runtimeRight = input;
        float pinnedLeft = input;
        float pinnedRight = input;
        const auto runtimeObservation =
            runtime.process(&runtimeLeft, &runtimeRight, reader.read(sample), sample);
        const auto pinnedObservation =
            pinned.processPrepared(&pinnedLeft, &pinnedRight, *prepared, sample);
        EXPECT_EQ(runtimeObservation.profileApplied, pinnedObservation.profileApplied)
            << "at sample " << sample;
        maxDifference =
            std::max(maxDifference, std::abs(static_cast<double>(runtimeLeft) - pinnedLeft));
        maxDifference =
            std::max(maxDifference, std::abs(static_cast<double>(runtimeRight) - pinnedRight));
        if (sample >= firstActivation && sample < gapStart)
            transitionFingerprint += std::abs(static_cast<double>(runtimeLeft));
    }

    RecordProperty("zero_fed_gap_live_prepared_max_difference", maxDifference);
    RecordProperty("zero_fed_gap_transition_fingerprint", transitionFingerprint);
    EXPECT_FLOAT_EQ(maxDifference, 0.0F);
    EXPECT_GT(transitionFingerprint, 0.0);
}

TEST(VoiceProfileProjectionTest, ReprepareRemovesPreviouslyAvailableCalibration) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.hasChest = config.hasFalsetto = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.falsetto = profile(VoiceProfileIdentity::Falsetto, 1200.0F);
    config.falsetto.mu = {0.0, 2.0, -0.5, 0.0};
    ASSERT_TRUE(projection.prepare(config));
    float left = 0.0F, right = 0.0F;
    for (int sample = 0; sample < 7200; ++sample)
        EXPECT_FALSE(projection.process(&left, &right, frame(), sample).profileApplied);
    EXPECT_TRUE(projection.process(&left, &right, frame(), 7200).profileApplied);
    config.hasFalsetto = false;
    ASSERT_TRUE(projection.prepare(config));
    EXPECT_FALSE(projection.process(&left, &right, frame(), 0).registerResult.valid);
    EXPECT_FALSE(projection.process(&left, &right, frame(), 7200).profileApplied);
}

TEST(VoiceProfileProjectionTest, DiscontinuousSamplesCannotEstablishAutoDwell) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.hasChest = config.hasFalsetto = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.falsetto = profile(VoiceProfileIdentity::Falsetto, 1200.0F);
    config.falsetto.mu = {0.0, 2.0, -0.5, 0.0};
    ASSERT_TRUE(projection.prepare(config));
    EXPECT_FALSE(projection.process(nullptr, nullptr, frame(), 0).profileApplied);
    EXPECT_FALSE(projection.process(nullptr, nullptr, frame(), 7200).profileApplied);
    for (int sample = 7201; sample < 14400; ++sample)
        EXPECT_FALSE(projection.process(nullptr, nullptr, frame(), sample).profileApplied);
    EXPECT_TRUE(projection.process(nullptr, nullptr, frame(), 14400).profileApplied);
    EXPECT_FALSE(projection.process(nullptr, nullptr, frame(), 14400).profileApplied);
    EXPECT_FALSE(projection.process(nullptr, nullptr, frame(), 100).profileApplied);
}

TEST(VoiceProfileProjectionTest, ManualBandsRemainSelectedDuringUnvoicedMaterial) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.mode = RegisterEstimator::Mode::ManualChest;
    config.hasChest = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.chest.calibrated = false;
    ASSERT_TRUE(projection.prepare(config));
    const auto observation = projection.process(nullptr, nullptr, ModulationFrame::neutral(), 0);
    EXPECT_TRUE(observation.profileApplied);
    EXPECT_FALSE(observation.registerResult.valid);
    EXPECT_DOUBLE_EQ(observation.registerResult.activity, 0.0);

    auto pitchOnly = frame();
    pitchOnly.validFlags = ModulationFrame::ValidPitch;
    pitchOnly.spectralCentroidHz = std::numeric_limits<float>::quiet_NaN();
    const auto voiced = projection.process(nullptr, nullptr, pitchOnly, 1);
    EXPECT_TRUE(voiced.profileApplied);
    EXPECT_TRUE(voiced.registerResult.valid);
    EXPECT_DOUBLE_EQ(voiced.registerResult.balance, 0.0);
    EXPECT_DOUBLE_EQ(voiced.registerResult.activity, 1.0);
}

TEST(VoiceProfileProjectionTest, MissingProfileBandsInheritBaseAndReportIt) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.mode = RegisterEstimator::Mode::ManualChest;
    config.hasChest = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.chest.dynamicBandCount = 0;
    config.baseBandCount = 1;
    ASSERT_TRUE(projection.prepare(config));
    const auto observation = projection.process(nullptr, nullptr, frame(), 0);
    EXPECT_TRUE(observation.profileApplied);
    EXPECT_TRUE(observation.usingBaseBands);
}

TEST(VoiceProfileProjectionTest, MalformedFeaturesCannotEstablishAutoDwell) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.hasChest = config.hasFalsetto = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.falsetto = profile(VoiceProfileIdentity::Falsetto, 1200.0F);
    config.falsetto.mu = {0.0, 2.0, -0.5, 0.0};
    ASSERT_TRUE(projection.prepare(config));
    auto invalid = frame();
    invalid.spectralCentroidHz = std::numeric_limits<float>::quiet_NaN();
    for (int sample = 0; sample <= 7200; ++sample) {
        const auto observation = projection.process(nullptr, nullptr, invalid, sample);
        EXPECT_FALSE(observation.registerResult.valid);
        EXPECT_FALSE(observation.profileApplied);
    }
}

// This is a shared M5 graph witness, not an authored JNI/OfflineMixdown witness.
TEST(VoiceProfileProjectionTest, SharedGraphMatchesIndependentEqAcrossBlockPartitions) {
    const auto render = [](std::size_t blockSize) {
        constexpr std::size_t frames = 8192;
        std::array<float, 2 * frames> output{};
        auto path = std::make_unique<M5SignalPath>();
        M5SignalPathConfig config{};
        config.enabled = true;
        config.requireModulation = false;
        config.requireHarmonic = false;
        config.requireTunedBass = false;
        config.voiceProfile.enabled = true;
        config.voiceProfile.mode = RegisterEstimator::Mode::ManualChest;
        config.voiceProfile.hasChest = true;
        config.voiceProfile.chest = profile(VoiceProfileIdentity::Chest, 1000.0F);
        config.voiceProfile.hasFalsetto = true;
        config.voiceProfile.falsetto = profile(VoiceProfileIdentity::Falsetto, 2000.0F);
        config.voiceProfile.sectionCount = 1;
        config.voiceProfile.sections[0] = {1000, 3000, VoiceProfileIdentity::Falsetto};
        config.voiceProfile.revision = 42;
        EXPECT_TRUE(path->prepare(config));
        EXPECT_GE(path->preparedBytes(), sizeof(M5SignalPath));
        dsp::DynamicBiquadEQ reference;
        reference.prepare(48000.0, 1);
        reference.setBands(config.voiceProfile.chest.dynamicBands.data(), 1);
        dsp::DynamicBiquadEQ falsettoReference;
        falsettoReference.prepare(48000.0, 1);
        falsettoReference.setBands(config.voiceProfile.falsetto.dynamicBands.data(), 1);
        double difference = 0.0;
        for (std::size_t start = 0; start < frames; start += blockSize) {
            const auto count = std::min(blockSize, frames - start);
            std::array<float, 2 * M5SignalPath::kMaxFrames> bass{}, riff{}, vocal{}, key{}, other{},
                wet{}, master{};
            for (std::size_t i = 0; i < count; ++i) {
                const auto sample = start + i;
                vocal[2 * i] = static_cast<float>(
                    0.5 * std::sin(2 * std::numbers::pi * 1000 * sample / 48000));
                vocal[2 * i + 1] = vocal[2 * i];
            }
            EXPECT_EQ(path->processInterleaved(bass.data(), riff.data(), vocal.data(), key.data(),
                                               other.data(), wet.data(), master.data(), count),
                      M5PathStatus::Ready);
            for (std::size_t i = 0; i < count; ++i) {
                float left = vocal[2 * i], right = vocal[2 * i + 1];
                float falsettoLeft = left, falsettoRight = right;
                float *channels[]{&left, &right};
                reference.process(channels, 2, 1);
                float *falsettoChannels[]{&falsettoLeft, &falsettoRight};
                falsettoReference.process(falsettoChannels, 2, 1);
                if (start + i >= 1000 && start + i < 3000) {
                    left = falsettoLeft;
                    right = falsettoRight;
                }
                EXPECT_FLOAT_EQ(master[2 * i], left);
                EXPECT_FLOAT_EQ(master[2 * i + 1], right);
                difference += std::abs(master[2 * i] - vocal[2 * i]);
            }
            std::copy_n(master.data(), 2 * count, output.data() + 2 * start);
            VoiceProfileObservation observation{};
            EXPECT_TRUE(path->tryReadVoiceProfileObservation(observation));
            EXPECT_EQ(observation.sampleIndex, static_cast<std::int64_t>(start + count - 1));
            EXPECT_EQ(observation.revision, 42U);
            EXPECT_TRUE(observation.profileApplied);
        }
        EXPECT_GT(difference, 100.0);
        path->reset();
        VoiceProfileObservation observation{};
        EXPECT_TRUE(path->tryReadVoiceProfileObservation(observation));
        EXPECT_EQ(observation.sampleIndex, -1);
        EXPECT_FALSE(observation.profileApplied);
        return output;
    };
    EXPECT_EQ(render(128), render(257));
}

TEST(VoiceProfileProjectionTest, SharedGraphConsumesPreparedTimelineAfterColdSeek) {
    auto policy = autoPolicy();
    policy.mode = RegisterEstimator::Mode::ManualChest;
    policy.sectionCount = 1;
    policy.sections[0] = {1000, 3000, VoiceProfileIdentity::Falsetto};
    const auto evidence = voicedTimeline(6000);
    const auto decisions = VoiceProfileDecisionTimeline::build(policy, evidence, 11, 23, 4096);
    ASSERT_TRUE(decisions);

    M5SignalPathConfig config{};
    config.enabled = true;
    config.requireModulation = false;
    config.requireHarmonic = false;
    config.requireTunedBass = false;
    config.voiceProfile = policy;
    config.voiceDecisionTimeline = &*decisions;
    config.projectSample = 1200;
    M5SignalPath path;
    ASSERT_TRUE(path.prepare(config));

    std::array<float, 2 * M5SignalPath::kMaxFrames> bass{}, riff{}, vocal{}, key{}, other{}, wet{},
        master{};
    ASSERT_EQ(path.processInterleaved(bass.data(), riff.data(), vocal.data(), key.data(),
                                      other.data(), wet.data(), master.data(), 1),
              M5PathStatus::Ready);
    VoiceProfileObservation observation{};
    ASSERT_TRUE(path.tryReadVoiceProfileObservation(observation));
    EXPECT_EQ(observation.sampleIndex, 1200);
    EXPECT_EQ(observation.effectiveProfile, VoiceProfileIdentity::Falsetto);
    EXPECT_TRUE(observation.profileApplied);

    path.setProjectSample(3500);
    ASSERT_EQ(path.processInterleaved(bass.data(), riff.data(), vocal.data(), key.data(),
                                      other.data(), wet.data(), master.data(), 1),
              M5PathStatus::Ready);
    ASSERT_TRUE(path.tryReadVoiceProfileObservation(observation));
    EXPECT_EQ(observation.sampleIndex, 3500);
    EXPECT_EQ(observation.effectiveProfile, VoiceProfileIdentity::Chest);
    EXPECT_TRUE(observation.profileApplied);
}

TEST(VoiceProfileProjectionTest, SnapshotHasNoValueBeforeFirstPublication) {
    VoiceProfileObservationSnapshot snapshot;
    VoiceProfileObservation destination{};
    destination.sampleIndex = 42;
    EXPECT_FALSE(snapshot.tryRead(destination));
    EXPECT_EQ(destination.sampleIndex, 42);
}

TEST(VoiceProfileProjectionTest,
     UnspecifiedManualUsesBaseDespiteCalibratedProfilesAndValidFeatures) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.mode = RegisterEstimator::Mode::ManualUnspecified;
    config.revision = 73;
    config.hasChest = config.hasFalsetto = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.falsetto = profile(VoiceProfileIdentity::Falsetto, 1200.0F);
    config.falsetto.mu = {0.0, 2.0, -0.5, 0.0};
    config.baseBandCount = 1;
    config.baseBands[0] = config.chest.dynamicBands[0];
    config.baseBands[0].frequencyHz = 800.0F;
    ASSERT_TRUE(projection.prepare(config));
    dsp::DynamicBiquadEQ base;
    base.prepare(config.sampleRate, 1);
    base.setBands(config.baseBands.data(), config.baseBandCount);
    for (int sample = 0; sample <= 7300; ++sample) {
        float left = .25F, right = -.5F, expectedLeft = left, expectedRight = right;
        float *channels[]{&expectedLeft, &expectedRight};
        base.process(channels, 2, 1);
        const auto observation = projection.process(&left, &right, frame(), sample);
        EXPECT_FLOAT_EQ(left, expectedLeft);
        EXPECT_FLOAT_EQ(right, expectedRight);
        EXPECT_EQ(observation.revision, 73u);
        EXPECT_FALSE(observation.profileApplied);
        EXPECT_TRUE(observation.usingBaseBands);
        EXPECT_FALSE(observation.registerResult.valid);
        EXPECT_EQ(observation.registerResult.label, RegisterEstimator::Result::Label::Unknown);
    }
}

TEST(VoiceProfileProjectionTest, SectionsOverrideUnspecifiedManualAndRestoreBaseAtEndsAndSeeks) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.mode = RegisterEstimator::Mode::ManualUnspecified;
    config.hasChest = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.sectionCount = 2;
    config.sections[0] = {10, 20, VoiceProfileIdentity::Chest};
    config.sections[1] = {20, 30, VoiceProfileIdentity::Falsetto}; // Missing, no substitution.
    ASSERT_TRUE(projection.prepare(config));
    for (const auto sample : {0, 10, 19, 20, 29, 30, 15, 9, 25}) {
        const auto observation =
            projection.process(nullptr, nullptr, ModulationFrame::neutral(), sample);
        EXPECT_EQ(observation.profileApplied, sample >= 10 && sample < 20);
        EXPECT_EQ(observation.usingBaseBands, sample < 10 || sample >= 20);
        EXPECT_FALSE(observation.registerResult.valid);
    }
    auto invalid = config;
    invalid.mode = static_cast<RegisterEstimator::Mode>(255);
    EXPECT_FALSE(projection.prepare(invalid));
    EXPECT_TRUE(projection.process(nullptr, nullptr, frame(), 10).profileApplied);
    EXPECT_FALSE(projection.process(nullptr, nullptr, frame(), 30).profileApplied);
}

TEST(VoiceProfileProjectionTest, SectionsOverrideManualAtHalfOpenBoundariesAndOnSeek) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.mode = RegisterEstimator::Mode::ManualChest;
    config.hasChest = config.hasFalsetto = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.falsetto = profile(VoiceProfileIdentity::Falsetto, 1200.0F);
    config.sectionCount = 2;
    config.sections[0] = {10, 20, VoiceProfileIdentity::Falsetto};
    config.sections[1] = {20, 30, VoiceProfileIdentity::Chest};
    ASSERT_TRUE(projection.prepare(config));
    for (const auto sample : {9, 10, 19, 20, 29, 30, 15, 0}) {
        const auto observation =
            projection.process(nullptr, nullptr, ModulationFrame::neutral(), sample);
        EXPECT_TRUE(observation.profileApplied);
        EXPECT_EQ(observation.effectiveProfile, sample >= 10 && sample < 20
                                                    ? VoiceProfileIdentity::Falsetto
                                                    : VoiceProfileIdentity::Chest);
        EXPECT_FALSE(observation.registerResult.valid);
    }
    config.sectionCount = 0;
    ASSERT_TRUE(projection.prepare(config));
    EXPECT_EQ(projection.process(nullptr, nullptr, frame(), 15).effectiveProfile,
              VoiceProfileIdentity::Chest);
}

TEST(VoiceProfileProjectionTest, UnavailableSectionProfileUsesBaseNotSessionManualProfile) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.mode = RegisterEstimator::Mode::ManualChest;
    config.hasChest = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.sectionCount = 1;
    config.sections[0] = {10, 20, VoiceProfileIdentity::Falsetto};
    ASSERT_TRUE(projection.prepare(config));
    EXPECT_TRUE(projection.process(nullptr, nullptr, frame(), 9).profileApplied);
    const auto missing = projection.process(nullptr, nullptr, frame(), 10);
    EXPECT_FALSE(missing.profileApplied);
    EXPECT_TRUE(missing.usingBaseBands);
    EXPECT_TRUE(projection.process(nullptr, nullptr, frame(), 20).profileApplied);
}

TEST(VoiceProfileProjectionTest, AutoDwellRestartsAfterManualSection) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.hasChest = config.hasFalsetto = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.falsetto = profile(VoiceProfileIdentity::Falsetto, 1200.0F);
    config.falsetto.mu = {0.0, 2.0, -0.5, 0.0};
    config.sectionCount = 1;
    config.sections[0] = {7201, 7300, VoiceProfileIdentity::Falsetto};
    ASSERT_TRUE(projection.prepare(config));
    VoiceProfileObservation observation{};
    for (int sample = 0; sample <= 7200; ++sample)
        observation = projection.process(nullptr, nullptr, frame(), sample);
    EXPECT_EQ(observation.registerResult.label, RegisterEstimator::Result::Label::Chest);
    for (int sample = 7201; sample < 7300; ++sample) {
        observation = projection.process(nullptr, nullptr, frame(), sample);
        EXPECT_EQ(observation.effectiveProfile, VoiceProfileIdentity::Falsetto);
    }
    for (int sample = 7300; sample < 14500; ++sample)
        EXPECT_FALSE(projection.process(nullptr, nullptr, frame(), sample).profileApplied);
    observation = projection.process(nullptr, nullptr, frame(), 14500);
    EXPECT_TRUE(observation.profileApplied);
    EXPECT_EQ(observation.effectiveProfile, VoiceProfileIdentity::Chest);
}

TEST(VoiceProfileProjectionTest, SectionValidationIsBoundedAndRetainsPreviousPreparedPolicy) {
    VoiceProfileProjection projection;
    VoiceProfileProjectionConfig config{};
    config.enabled = true;
    config.mode = RegisterEstimator::Mode::ManualChest;
    config.hasChest = true;
    config.chest = profile(VoiceProfileIdentity::Chest, 400.0F);
    config.sectionCount = config.sections.size();
    for (std::size_t i = 0; i < config.sectionCount; ++i)
        config.sections[i] = {static_cast<std::int64_t>(2 * i),
                              static_cast<std::int64_t>(2 * i + 1), VoiceProfileIdentity::Chest};
    ASSERT_TRUE(projection.prepare(config));
    const auto reject = [&](const VoiceProfileProjectionConfig &invalid) {
        EXPECT_FALSE(projection.prepare(invalid));
        EXPECT_TRUE(projection.process(nullptr, nullptr, frame(), 0).profileApplied);
    };
    auto invalid = config;
    invalid.sectionCount = config.sections.size() + 1;
    reject(invalid);
    invalid = config;
    invalid.sections[0].startSample = -1;
    reject(invalid);
    invalid = config;
    invalid.sections[0].endSample = 0;
    reject(invalid);
    invalid = config;
    invalid.sections[1].startSample = 0;
    reject(invalid);
    invalid = config;
    invalid.sections[0].profile = static_cast<VoiceProfileIdentity>(255);
    reject(invalid);
    EXPECT_TRUE(projection.process(nullptr, nullptr, frame(), 254).profileApplied);
}

TEST(VoiceProfileProjectionTest, ConcurrentSnapshotsNeverCombineDifferentPublications) {
    VoiceProfileObservationSnapshot snapshot;
    const auto makeObservation = [](std::int64_t sample) {
        VoiceProfileObservation observation{};
        observation.sampleIndex = sample;
        observation.revision = static_cast<std::uint64_t>(sample);
        observation.registerResult.balance = static_cast<double>(sample);
        observation.registerResult.activity = static_cast<double>(sample + 1);
        observation.registerResult.confidence = static_cast<double>(sample + 2);
        observation.pitchConfidence = static_cast<double>(sample + 3);
        observation.registerResult.label = RegisterEstimator::Result::Label::Falsetto;
        observation.registerResult.neutral = false;
        observation.registerResult.valid = true;
        observation.effectiveProfile = VoiceProfileIdentity::Falsetto;
        observation.profileApplied = true;
        observation.usingBaseBands = false;
        return observation;
    };
    snapshot.publish(makeObservation(0));
    std::atomic<bool> finished{false};
    std::thread writer([&] {
        for (std::int64_t sample = 1; sample <= 20000; ++sample)
            snapshot.publish(makeObservation(sample));
        finished.store(true);
    });
    bool consistent = true;
    do {
        VoiceProfileObservation observation{};
        if (!snapshot.tryRead(observation))
            continue;
        const auto sample = observation.sampleIndex;
        consistent =
            consistent && observation.revision == static_cast<std::uint64_t>(sample) &&
            observation.registerResult.balance == static_cast<double>(sample) &&
            observation.registerResult.activity == static_cast<double>(sample + 1) &&
            observation.registerResult.confidence == static_cast<double>(sample + 2) &&
            observation.pitchConfidence == static_cast<double>(sample + 3) &&
            observation.registerResult.label == RegisterEstimator::Result::Label::Falsetto &&
            !observation.registerResult.neutral && observation.registerResult.valid &&
            observation.effectiveProfile == VoiceProfileIdentity::Falsetto &&
            observation.profileApplied && !observation.usingBaseBands;
    } while (!finished.load());
    writer.join();
    EXPECT_TRUE(consistent);
    VoiceProfileObservation final{};
    ASSERT_TRUE(snapshot.tryRead(final));
    EXPECT_EQ(final.sampleIndex, 20000);
}
} // namespace
