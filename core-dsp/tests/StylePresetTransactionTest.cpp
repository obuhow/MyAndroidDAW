#include "dsp/StylePresetTransaction.h"
#include "dsp/SignalPath.h"

#include <array>
#include <atomic>
#include <cmath>
#include <gtest/gtest.h>
#include <limits>
#include <thread>
#include <vector>

namespace {

TEST(NativeStyleValidation, PayloadShapeIsCheckedBeforeArrayReads) {
    EXPECT_TRUE(dsp::isStylePresetPayloadShapeValid(16, 24, 11));
    EXPECT_FALSE(dsp::isStylePresetPayloadShapeValid(15, 24, 11));
    EXPECT_FALSE(dsp::isStylePresetPayloadShapeValid(16, 25, 11));
    EXPECT_FALSE(
        dsp::isStylePresetPayloadShapeValid((dsp::DynamicBiquadEQ::kMaxBands + 1) * 8, 0, 11));
    EXPECT_FALSE(
        dsp::isStylePresetPayloadShapeValid(0, (dsp::SidechainUnmasker::kMaxBands + 1) * 8, 11));
    EXPECT_FALSE(dsp::isStylePresetPayloadShapeValid(0, 0, 10));
}

TEST(NativeStyleValidation, UnmaskBandsUseSpec012LimitsThroughTheFinalBand) {
    dsp::StyleSnapshotData control;
    dsp::StyleSnapshot publisher;
    const std::array<float, 11> reverb{500, 6000, 25, -20, 3, 5, 150, 1.8f, .3f, 2, 0};
    const std::array<float, 8> upper{8000, 10, 0, 20, 200, 1000, 0, 1};
    for (int mode : {1, 2}) {
        SCOPED_TRACE(mode);
        const float minCut = mode == 1 ? -12.0f : -18.0f;
        const std::array<float, 8> lower{200, .5f, -60, 1, .5f, 5, minCut, 0};
        std::array<float, 8 * dsp::SidechainUnmasker::kMaxBands> unmask{};
        for (std::size_t i = 0; i < unmask.size(); ++i)
            unmask[i] = (i < 8 ? lower : upper)[i % 8];
        const auto apply = [&](const auto &bands) {
            return dsp::applyStylePresetTransaction(control, publisher, {}, bands, reverb, false,
                                                    true, mode, true);
        };
        ASSERT_TRUE(apply(unmask));
        EXPECT_FLOAT_EQ(publisher.load().wetGainDb, 2.0f);
        const auto version = publisher.load().version;
        const auto reject = [&](std::size_t field, float badValue) {
            auto bad = unmask;
            bad[bad.size() - 8 + field] = badValue;
            EXPECT_FALSE(apply(bad)) << "field " << field << ": " << badValue;
            EXPECT_EQ(publisher.load().version, version);
        };
        for (std::size_t field = 0; field < upper.size() - 1; ++field) {
            reject(field, std::nextafter(lower[field], -std::numeric_limits<float>::infinity()));
            reject(field, std::nextafter(upper[field], std::numeric_limits<float>::infinity()));
        }
        reject(7, .5f);
        reject(0, std::numeric_limits<float>::quiet_NaN());
    }
}

TEST(AtomicStylePresetApplication, InvalidPresetDoesNotChangeOrPublish) {
    dsp::StyleSnapshotData control;
    dsp::StyleSnapshot publisher;
    const std::array<float, 11> reverb{500, 6000, 25, -20, 3, 5, 150, 1.8f, .3f, -12, 0};
    const std::array<float, 8> band{1000, 1, -20, 2, 10, 100, -6, 1};
    ASSERT_TRUE(dsp::applyStylePresetTransaction(control, publisher, band, band, reverb, true, true,
                                                 2, true));
    const auto before = publisher.load();
    auto invalid = band;
    invalid[0] = 0;
    EXPECT_FALSE(dsp::applyStylePresetTransaction(control, publisher, invalid, band, reverb, true,
                                                  true, 2, true));
    const auto after = publisher.load();
    EXPECT_FLOAT_EQ(after.dynamicEqBands[0].frequencyHz, before.dynamicEqBands[0].frequencyHz);
    EXPECT_EQ(after.version, before.version);
    EXPECT_FLOAT_EQ(control.dynamicEqBands[0].frequencyHz, before.dynamicEqBands[0].frequencyHz);
}

TEST(AtomicStylePresetApplication, AcceptsAThenCAndPreservesProjectReverb) {
    dsp::StyleSnapshotData control;
    dsp::StyleSnapshot publisher;
    control.styleIntensity = .4f;
    control.masterReverb.roomSize = .7f;
    const std::array<float, 11> reverb{500, 6000, 25, -20, 3, 5, 150, 1.8f, .3f, -12, 0};
    std::array<float, 8> band{1000, 1, -20, 2, 10, 100, -6, 1};
    ASSERT_TRUE(dsp::applyStylePresetTransaction(control, publisher, band, {}, reverb, true, false,
                                                 2, false));
    band[0] = 3000;
    ASSERT_TRUE(dsp::applyStylePresetTransaction(control, publisher, band, {}, reverb, true, false,
                                                 2, false));
    const auto snapshot = publisher.load();
    EXPECT_FLOAT_EQ(snapshot.dynamicEqBands[0].frequencyHz, 3000);
    EXPECT_FLOAT_EQ(snapshot.styleIntensity, .4f);
    EXPECT_FLOAT_EQ(snapshot.masterReverb.roomSize, .7f);
    EXPECT_EQ(snapshot.version, 2u);
}

TEST(AtomicStylePresetApplication, PublishesOnceForAAndCAndNeverForInvalidB) {
    dsp::StyleSnapshotData control;
    dsp::StyleSnapshot publisher;
    const std::array<float, 11> reverb{500, 6000, 25, -20, 3, 5, 150, 1.8f, .3f, -12, 0};
    const std::array<float, 8> a{500, 1, -20, 2, 10, 100, -6, 1};
    const std::array<float, 8> c{6000, 4, -35, 8, 40, 500, -18, 0};

    ASSERT_TRUE(
        dsp::applyStylePresetTransaction(control, publisher, a, {}, reverb, true, false, 2, false));
    const auto afterA = publisher.load();
    EXPECT_EQ(afterA.version, 1u);
    EXPECT_FLOAT_EQ(afterA.dynamicEqBands[0].frequencyHz, 500);

    auto invalidB = c;
    invalidB.back() = 2;
    EXPECT_FALSE(dsp::applyStylePresetTransaction(control, publisher, invalidB, {}, reverb, true,
                                                  false, 2, false));
    const auto afterB = publisher.load();
    EXPECT_EQ(afterB.version, afterA.version);
    EXPECT_FLOAT_EQ(afterB.dynamicEqBands[0].frequencyHz, 500);

    ASSERT_TRUE(
        dsp::applyStylePresetTransaction(control, publisher, c, {}, reverb, true, false, 2, false));
    const auto afterC = publisher.load();
    EXPECT_EQ(afterC.version, 2u);
    EXPECT_FLOAT_EQ(afterC.dynamicEqBands[0].frequencyHz, 6000);
}

TEST(StylePresetInactiveBands, SignalPathKeepsIndexesAndIgnoresInactiveBands) {
    constexpr std::size_t frames = 256;
    const std::array<float, 11> reverb{500, 6000, 25, -20, 3, 5, 150, 1.8f, .3f, -12, 0};
    const std::array<float, 24> dynamic{
        500, 1,   -35, 3, 1,    100, -9,  1, 1500, 2,   -35, 3,
        1,   100, -9,  1, 3500, 3,   -35, 3, 1,    100, -9,  1,
    };
    const std::array<float, 24> unmask{
        500, 1,   -35, 3, 1,    100, -9,  1, 1500, 2,   -35, 3,
        1,   100, -9,  1, 3500, 3,   -35, 3, 1,    100, -9,  1,
    };
    const std::array<float, 3> frequencies{500, 1500, 3500};
    std::array<float, frames * 2> vocal{}, keys{}, output{}, referenceOutput{};
    for (std::size_t i = 0; i < frames; ++i) {
        const float sample =
            0.6f * std::sin(2.0f * 3.14159265f * 1500.0f * static_cast<float>(i) / 48000.0f);
        vocal[2 * i] = vocal[2 * i + 1] = sample;
        keys[2 * i] = keys[2 * i + 1] = sample;
    }

    for (std::size_t inactiveIndex = 0; inactiveIndex < 3; ++inactiveIndex) {
        SCOPED_TRACE(inactiveIndex);
        auto inactiveDynamic = dynamic;
        auto inactiveUnmask = unmask;
        inactiveDynamic[inactiveIndex * 8 + 7] = 0;
        inactiveUnmask[inactiveIndex * 8 + 7] = 0;
        dsp::StyleSnapshotData control;
        dsp::StyleSnapshot publisher;
        ASSERT_TRUE(dsp::applyStylePresetTransaction(control, publisher, inactiveDynamic,
                                                     inactiveUnmask, reverb, true, true, 2, false));
        const auto snapshot = publisher.load();

        std::array<dsp::SignalPathTrack, 2> mapped{}, compact{};
        mapped[0].data = compact[0].data = vocal.data();
        mapped[0].numFrames = compact[0].numFrames = frames;
        mapped[0].trackIndex = compact[0].trackIndex = 0;
        mapped[0].trackId = compact[0].trackId = 7;
        mapped[0].role = compact[0].role = dsp::TrackRole::Vocal;
        mapped[0].dynamicEqBandCount = snapshot.dynamicEqBandCount;
        std::size_t compactCount = 0;
        for (std::size_t band = 0; band < snapshot.dynamicEqBandCount; ++band) {
            mapped[0].dynamicEqBands[band] = snapshot.dynamicEqBands[band];
            EXPECT_FLOAT_EQ(snapshot.dynamicEqBands[band].frequencyHz, frequencies[band]);
            if (snapshot.dynamicEqBands[band].isActive)
                compact[0].dynamicEqBands[compactCount++] = snapshot.dynamicEqBands[band];
        }
        compact[0].dynamicEqBandCount = compactCount;

        for (auto *tracks : {&mapped, &compact}) {
            (*tracks)[1].data = keys.data();
            (*tracks)[1].numFrames = frames;
            (*tracks)[1].trackIndex = 1;
            (*tracks)[1].trackId = 8;
            (*tracks)[1].role = dsp::TrackRole::Keys;
            (*tracks)[1].unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
        }
        mapped[1].unmaskBandCount = snapshot.unmaskBandCount;
        compactCount = 0;
        for (std::size_t band = 0; band < snapshot.unmaskBandCount; ++band) {
            mapped[1].unmaskBands[band] = snapshot.unmaskBands[band];
            EXPECT_FLOAT_EQ(snapshot.unmaskBands[band].frequencyHz, frequencies[band]);
            if (snapshot.unmaskBands[band].isActive)
                compact[1].unmaskBands[compactCount++] = snapshot.unmaskBands[band];
        }
        compact[1].unmaskBandCount = compactCount;

        dsp::SignalPath path, reference;
        path.prepare(48000);
        reference.prepare(48000);
        for (int block = 0; block < 40; ++block) {
            path.process(mapped, output.data(), frames, 1.0f, {}, {}, 1.0f);
            reference.process(compact, referenceOutput.data(), frames, 1.0f, {}, {}, 1.0f);
        }
        for (std::size_t i = 0; i < output.size(); ++i)
            EXPECT_NEAR(output[i], referenceOutput[i], 1.0e-6f);

        EXPECT_FLOAT_EQ(path.lastDynamicBandReductionDb(0, 7, inactiveIndex, 0), 0.0f);
        EXPECT_FLOAT_EQ(path.lastDynamicBandReductionDb(0, 7, inactiveIndex, 1), 0.0f);
        const auto frame = path.trackReductionFrame(0, 7);
        EXPECT_TRUE(std::isnan(frame.dynamicDetector[inactiveIndex]));
        EXPECT_FLOAT_EQ(path.lastUnmaskBandReductionDb(inactiveIndex), 0.0f);
        EXPECT_TRUE(std::isnan(path.keysReductionFrame().unmaskDetector[inactiveIndex]));

        inactiveDynamic[inactiveIndex * 8 + 7] = 1;
        inactiveUnmask[inactiveIndex * 8 + 7] = 1;
        ASSERT_TRUE(dsp::applyStylePresetTransaction(control, publisher, inactiveDynamic,
                                                     inactiveUnmask, reverb, true, true, 2, false));
        const auto reactivated = publisher.load();
        EXPECT_TRUE(reactivated.dynamicEqBands[inactiveIndex].isActive);
        EXPECT_TRUE(reactivated.unmaskBands[inactiveIndex].isActive);
        for (std::size_t band = 0; band < reactivated.dynamicEqBandCount; ++band)
            mapped[0].dynamicEqBands[band] = reactivated.dynamicEqBands[band];
        for (std::size_t band = 0; band < reactivated.unmaskBandCount; ++band)
            mapped[1].unmaskBands[band] = reactivated.unmaskBands[band];
        for (int block = 0; block < 40; ++block)
            path.process(mapped, output.data(), frames, 1.0f, {}, {}, 1.0f);
        EXPECT_LT(path.lastDynamicBandReductionDb(0, 7, inactiveIndex, 0), 0.0f);
        EXPECT_LT(path.lastUnmaskBandReductionDb(inactiveIndex), 0.0f);
    }
}

TEST(StyleSnapshotNeverMixesPresets, TripleBufferPublishesWholePresetSnapshots) {
    dsp::StyleSnapshotData control;
    dsp::StyleSnapshot publisher;
    const std::array<float, 11> reverb{500, 6000, 25, -20, 3, 5, 150, 1.8f, .3f, -12, 0};
    const std::array<float, 8> a{500, 1, -20, 2, 10, 100, -6, 1};
    const std::array<float, 8> c{6000, 4, -35, 8, 40, 500, -18, 0};
    ASSERT_TRUE(
        dsp::applyStylePresetTransaction(control, publisher, a, {}, reverb, true, false, 2, false));
    std::atomic<bool> done{false};
    std::atomic<bool> coherent{true};
    std::thread consumer([&] {
        while (!done.load(std::memory_order_acquire)) {
            const auto s = publisher.load();
            const auto f = s.dynamicEqBands[0].frequencyHz;
            if (f == 500) {
                if (s.dynamicEqBands[0].q != 1 || s.dynamicEqBands[0].depthDb != -6)
                    coherent.store(false);
            } else if (f == 6000) {
                if (s.dynamicEqBands[0].q != 4 || s.dynamicEqBands[0].depthDb != -18)
                    coherent.store(false);
            } else {
                coherent.store(false);
            }
        }
    });
    for (int i = 0; i < 10000; ++i) {
        const auto &preset = (i & 1) ? a : c;
        ASSERT_TRUE(dsp::applyStylePresetTransaction(control, publisher, preset, {}, reverb, true,
                                                     false, 2, false));
    }
    done.store(true, std::memory_order_release);
    consumer.join();
    EXPECT_TRUE(coherent.load());
}

TEST(NativeStyleValidationRejectsMalformedPayload, InvalidValuesLeavePublishedStateUntouched) {
    dsp::StyleSnapshotData control;
    dsp::StyleSnapshot publisher;
    const std::array<float, 11> reverb{500, 6000, 25, -20, 3, 5, 150, 1.8f, .3f, -12, 0};
    const std::array<float, 8> band{1000, 1, -20, 2, 10, 100, -6, 1};
    ASSERT_TRUE(dsp::applyStylePresetTransaction(control, publisher, band, {}, reverb, true, false,
                                                 2, false));
    const auto before = publisher.load();
    const auto expectRejected = [&](auto dynamic, std::int32_t mode) {
        EXPECT_FALSE(dsp::applyStylePresetTransaction(control, publisher, dynamic, {}, reverb, true,
                                                      false, mode, false));
        EXPECT_EQ(publisher.load().version, before.version);
        EXPECT_EQ(control.dynamicEqBands[0].frequencyHz, before.dynamicEqBands[0].frequencyHz);
    };
    std::array<float, 72> overCapacity{};
    expectRejected(overCapacity, 2);
    std::array<float, 7> mismatched{};
    expectRejected(mismatched, 2);
    auto nanBand = band;
    nanBand[0] = std::numeric_limits<float>::quiet_NaN();
    expectRejected(nanBand, 2);
    auto infBand = band;
    infBand[0] = std::numeric_limits<float>::infinity();
    expectRejected(infBand, 2);
    expectRejected(band, 99);
    auto invalidLast = band;
    invalidLast[7] = 2;
    expectRejected(invalidLast, 2);
}

} // namespace
