#include "dsp/SignalPath.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

TEST(SignalPathTest, MixesTwoTracks) {
    dsp::SignalPath sp;
    sp.prepare(48000.0);

    std::vector<float> a(256 * 2, 0.5f);
    std::vector<float> b(256 * 2, 0.25f);
    std::vector<dsp::SignalPathTrack> tracks(2);
    tracks[0].data = a.data();
    tracks[0].channels = 2;
    tracks[0].numFrames = 256;
    tracks[0].mix.gain = 1.0f;
    tracks[0].mix.pan = 0.0f;
    tracks[1].data = b.data();
    tracks[1].channels = 2;
    tracks[1].numFrames = 256;
    tracks[1].mix.gain = 1.0f;
    tracks[1].mix.pan = 0.0f;

    std::vector<float> out(256 * 2, 0.0f);
    dsp::MasterLimiterParams lp{};
    dsp::SmartReverbParams rp{};
    rp.enabled = false;
    sp.process(tracks, out.data(), 256, 1.0f, lp, rp);
    EXPECT_NEAR(out[0], 0.53033f, 1e-3f);
}

TEST(SignalPathTest, RoleDefaultOther) { EXPECT_EQ(static_cast<int>(dsp::TrackRole::Other), 6); }

namespace {
void runStyleChain(float intensity, float &dynamicDb, float &unmaskDb) {
    constexpr std::size_t n = 4096;
    std::vector<float> sine(n * 2, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        const float v = std::sin(2.0f * 3.14159265f * 200.0f * static_cast<float>(i) / 48000.0f);
        sine[2 * i] = v;
        sine[2 * i + 1] = v;
    }

    dsp::SignalPath sp;
    sp.prepare(48000.0);

    std::vector<dsp::SignalPathTrack> tracks(2);
    tracks[0].data = sine.data();
    tracks[0].channels = 2;
    tracks[0].numFrames = n;
    tracks[0].mix.gain = 1.0f;
    tracks[0].role = dsp::TrackRole::Vocal;
    tracks[0].dynamicEqBandCount = 1;
    tracks[0].dynamicEqBands[0].frequencyHz = 200.0f;
    tracks[0].dynamicEqBands[0].q = 2.0f;
    tracks[0].dynamicEqBands[0].thresholdDb = -20.0f;
    tracks[0].dynamicEqBands[0].ratio = 3.0f;
    tracks[0].dynamicEqBands[0].depthDb = -6.0f;
    tracks[0].dynamicEqBands[0].isActive = true;

    tracks[1].data = sine.data();
    tracks[1].channels = 2;
    tracks[1].numFrames = n;
    tracks[1].mix.gain = 1.0f;
    tracks[1].role = dsp::TrackRole::Keys;
    tracks[1].unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
    tracks[1].unmaskBandCount = 1;
    tracks[1].unmaskBands[0].frequencyHz = 200.0f;
    tracks[1].unmaskBands[0].q = 3.0f;
    tracks[1].unmaskBands[0].thresholdDb = -20.0f;
    tracks[1].unmaskBands[0].ratio = 3.0f;
    tracks[1].unmaskBands[0].maxReductionDb = -6.0f;
    tracks[1].unmaskBands[0].isActive = true;

    std::vector<float> out(n * 2, 0.0f);
    dsp::MasterLimiterParams lp{};
    dsp::SmartReverbParams rp{};
    rp.enabled = false;
    sp.process(tracks, out.data(), n, 1.0f, lp, rp, intensity);
    dynamicDb = sp.lastDynamicBandReductionDb(0);
    unmaskDb = sp.lastUnmaskReductionDb();
}
} // namespace

// Spec 014: intensity scales the authored cuts at the block boundary. 0 % is a full
// bypass; 200 % must cut clearly deeper than the authored 100 % preset.
TEST(SignalPathTest, StyleIntensityScalesPresetCuts) {
    float dyn100 = 0.0f;
    float unm100 = 0.0f;
    float dyn200 = 0.0f;
    float unm200 = 0.0f;
    float dynOff = 1.0f;
    float unmOff = 1.0f;

    runStyleChain(1.0f, dyn100, unm100);
    runStyleChain(2.0f, dyn200, unm200);
    runStyleChain(0.0f, dynOff, unmOff);

    EXPECT_FLOAT_EQ(dynOff, 0.0f);
    EXPECT_FLOAT_EQ(unmOff, 0.0f);
    EXPECT_LT(dyn100, -1.0f);
    EXPECT_LT(unm100, -1.0f);
    EXPECT_LT(dyn200, dyn100 - 1.0f);
    EXPECT_LT(unm200, unm100 - 1.0f);
}

TEST(SignalPathTest, StereoReverbRespondsToImpulse) {
    dsp::SignalPath sp;
    sp.prepare(48000.0);

    std::vector<float> impulse(4096 * 2, 0.0f);
    impulse[0] = 1.0f;
    impulse[1] = 1.0f;

    std::vector<dsp::SignalPathTrack> tracks(1);
    tracks[0].data = impulse.data();
    tracks[0].channels = 2;
    tracks[0].numFrames = 4096;
    tracks[0].mix.gain = 1.0f;
    tracks[0].mix.pan = 0.0f;
    tracks[0].reverbSend = 1.0f;

    std::vector<float> out(4096 * 2, 0.0f);
    dsp::MasterLimiterParams lp{};
    dsp::SmartReverbParams rp{};
    rp.enabled = false;
    rp.reverb.enabled = true;
    rp.reverb.roomSize = 0.5f;
    rp.reverb.damping = 0.5f;
    rp.reverb.width = 1.0f;
    rp.reverb.returnGain = 0.5f;

    sp.process(tracks, out.data(), 4096, 1.0f, lp, rp);

    float tailEnergy = 0.0f;
    for (std::size_t i = 1300 * 2; i < out.size(); ++i) {
        tailEnergy += std::abs(out[i]);
    }
    EXPECT_GT(tailEnergy, 1e-4f);
}

TEST(SignalPathTest, ZeroReverbSendGivesZeroWetOutput) {
    dsp::SignalPath sp;
    sp.prepare(48000.0);

    std::vector<float> impulse(256 * 2, 0.0f);
    impulse[0] = 1.0f;
    impulse[1] = 1.0f;

    std::vector<dsp::SignalPathTrack> tracks(1);
    tracks[0].data = impulse.data();
    tracks[0].channels = 2;
    tracks[0].numFrames = 256;
    tracks[0].mix.gain = 1.0f;
    tracks[0].mix.pan = 0.0f;
    tracks[0].reverbSend = 0.0f;

    std::vector<float> out(256 * 2, 0.0f);
    dsp::MasterLimiterParams lp{};
    dsp::SmartReverbParams rp{};
    rp.enabled = false;
    rp.reverb.enabled = true;
    rp.reverb.roomSize = 0.5f;
    rp.reverb.damping = 0.5f;
    rp.reverb.width = 1.0f;
    rp.reverb.returnGain = 0.5f;

    sp.process(tracks, out.data(), 256, 1.0f, lp, rp);

    for (std::size_t i = 2; i < out.size(); ++i) {
        EXPECT_FLOAT_EQ(out[i], 0.0f);
    }
}
TEST(SignalPathTest, AttenuationNonZeroForSineAboveThreshold) {
    const std::size_t n = 4096;
    std::vector<float> sine(n * 2, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        const float v = std::sin(2.0f * 3.14159265f * 200.0f * static_cast<float>(i) / 48000.0f);
        sine[2 * i] = v;
        sine[2 * i + 1] = v;
    }

    dsp::SignalPath sp;
    sp.prepare(48000.0);

    std::vector<dsp::SignalPathTrack> tracks(2);
    // Vocal: dynamic EQ band at 200 Hz.
    tracks[0].data = sine.data();
    tracks[0].channels = 2;
    tracks[0].numFrames = n;
    tracks[0].mix.gain = 1.0f;
    tracks[0].mix.pan = 0.0f;
    tracks[0].role = dsp::TrackRole::Vocal;
    tracks[0].dynamicEqBandCount = 1;
    tracks[0].dynamicEqBands[0].frequencyHz = 200.0f;
    tracks[0].dynamicEqBands[0].q = 2.0f;
    tracks[0].dynamicEqBands[0].thresholdDb = -20.0f;
    tracks[0].dynamicEqBands[0].ratio = 3.0f;
    tracks[0].dynamicEqBands[0].depthDb = -6.0f;
    tracks[0].dynamicEqBands[0].isActive = true;

    // Keys: sidechain unmasking band at 200 Hz.
    tracks[1].data = sine.data();
    tracks[1].channels = 2;
    tracks[1].numFrames = n;
    tracks[1].mix.gain = 1.0f;
    tracks[1].mix.pan = 0.0f;
    tracks[1].role = dsp::TrackRole::Keys;
    tracks[1].unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
    tracks[1].unmaskBandCount = 1;
    tracks[1].unmaskBands[0].frequencyHz = 200.0f;
    tracks[1].unmaskBands[0].q = 3.0f;
    tracks[1].unmaskBands[0].thresholdDb = -20.0f;
    tracks[1].unmaskBands[0].ratio = 3.0f;
    tracks[1].unmaskBands[0].maxReductionDb = -6.0f;
    tracks[1].unmaskBands[0].isActive = true;

    std::vector<float> out(n * 2, 0.0f);
    dsp::MasterLimiterParams lp{};
    dsp::SmartReverbParams rp{};
    rp.enabled = false;
    sp.process(tracks, out.data(), n, 1.0f, lp, rp);

    EXPECT_LT(sp.lastDynamicBandReductionDb(0), 0.0f);
    EXPECT_LT(sp.lastUnmaskReductionDb(), 0.0f);
}

// Regression for the on-device chain (Spec 014): the audio callback re-publishes the
// same preset bands and processes small blocks (a few hundred frames), not one large
// 4096-frame block. The detector state must survive across those calls — the old code
// called setBands()/setSidechainBands() on every block, which zeroed the envelope
// before it could cross the threshold, so reductions stayed at/near 0 dB on device.
TEST(SignalPathTest, ChunkedProcessingSustainsReductionsAcrossBlocks) {
    constexpr std::size_t kChunk = 32;
    constexpr std::size_t kChunks = 400;
    const std::size_t total = kChunk * kChunks;

    std::vector<float> sine(total * 2, 0.0f);
    for (std::size_t i = 0; i < total; ++i) {
        const float v = std::sin(2.0f * 3.14159265f * 200.0f * static_cast<float>(i) / 48000.0f);
        sine[2 * i] = v;
        sine[2 * i + 1] = v;
    }

    dsp::SignalPath sp;
    sp.prepare(48000.0);

    std::vector<dsp::SignalPathTrack> tracks(2);
    tracks[0].channels = 2;
    tracks[0].mix.gain = 1.0f;
    tracks[0].role = dsp::TrackRole::Vocal;
    tracks[0].dynamicEqBandCount = 1;
    tracks[0].dynamicEqBands[0].frequencyHz = 200.0f;
    tracks[0].dynamicEqBands[0].q = 2.0f;
    tracks[0].dynamicEqBands[0].thresholdDb = -20.0f;
    tracks[0].dynamicEqBands[0].ratio = 3.0f;
    tracks[0].dynamicEqBands[0].depthDb = -6.0f;
    tracks[0].dynamicEqBands[0].isActive = true;

    tracks[1].channels = 2;
    tracks[1].mix.gain = 1.0f;
    tracks[1].role = dsp::TrackRole::Keys;
    tracks[1].unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
    tracks[1].unmaskBandCount = 1;
    tracks[1].unmaskBands[0].frequencyHz = 200.0f;
    tracks[1].unmaskBands[0].q = 3.0f;
    tracks[1].unmaskBands[0].thresholdDb = -20.0f;
    tracks[1].unmaskBands[0].ratio = 3.0f;
    tracks[1].unmaskBands[0].maxReductionDb = -6.0f;
    tracks[1].unmaskBands[0].isActive = true;

    std::vector<float> out(kChunk * 2, 0.0f);
    dsp::MasterLimiterParams lp{};
    dsp::SmartReverbParams rp{};
    rp.enabled = false;
    float minDynamic = 0.0f;
    float minUnmask = 0.0f;
    for (std::size_t c = 0; c < kChunks; ++c) {
        tracks[0].data = sine.data() + c * kChunk * 2;
        tracks[0].numFrames = kChunk;
        tracks[1].data = sine.data() + c * kChunk * 2;
        tracks[1].numFrames = kChunk;
        sp.process(tracks, out.data(), kChunk, 1.0f, lp, rp);
        minDynamic = std::min(minDynamic, sp.lastDynamicBandReductionDb(0));
        minUnmask = std::min(minUnmask, sp.lastUnmaskReductionDb());
    }

    EXPECT_LT(minDynamic, -1.0f);
    EXPECT_LT(minUnmask, -1.0f);
}

// Spec 014: switching Solo must not step the waveform. The non-soloed track fades out
// over the block instead of disappearing on the first sample; after the 10 ms ramp the
// steady state is exactly the soloed track.
TEST(SignalPathTest, SoloTransitionIsRamped) {
    constexpr std::size_t n = 1024;
    dsp::SignalPath sp;
    sp.prepare(48000.0);

    std::vector<float> a(n, 0.5f);
    std::vector<float> b(n, 0.5f);
    std::vector<dsp::SignalPathTrack> tracks(2);
    for (std::size_t i = 0; i < 2; ++i) {
        tracks[i].channels = 1;
        tracks[i].numFrames = n;
        tracks[i].mix.gain = 1.0f;
    }
    tracks[0].data = a.data();
    tracks[1].data = b.data();

    std::vector<float> out(n * 2, 0.0f);
    dsp::MasterLimiterParams lp{};
    dsp::SmartReverbParams rp{};
    rp.enabled = false;

    sp.process(tracks, out.data(), n, 1.0f, lp, rp);
    const float bothTracks = out[0];
    ASSERT_NEAR(bothTracks, 0.70711f, 1e-3f);

    tracks[0].mix.solo = true;
    sp.process(tracks, out.data(), n, 1.0f, lp, rp);

    // Not an instantaneous step: the first sample keeps most of the other track.
    EXPECT_LT(out[0], bothTracks);
    EXPECT_GT(out[0], bothTracks * 0.9f);
    // 10 ms at 48 kHz = 480 frames; afterwards only the soloed track remains.
    EXPECT_NEAR(out[2 * 600], 0.35355f, 1e-3f);
}
