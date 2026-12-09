#include "dsp/SignalPath.h"
#include "TemporaryPath.h"
#include "dsp/OfflineMixdown.h"
#include "dsp/ReductionPublication.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

TEST(SignalPathTest, SidechainDetectorTimeConstantsFollowNewSampleRate) {
    constexpr int rate = 96000;
    constexpr std::size_t frames = 96;
    std::array<float, frames * 2> vocal{}, keys{}, actual{}, expected{};
    std::array<dsp::SignalPathTrack, 2> tracks{};
    tracks[0].data = vocal.data();
    tracks[0].numFrames = frames;
    tracks[0].role = dsp::TrackRole::Vocal;
    tracks[1].data = keys.data();
    tracks[1].numFrames = frames;
    tracks[1].role = dsp::TrackRole::Keys;
    tracks[1].unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
    tracks[1].unmaskBandCount = 1;
    tracks[1].unmaskBands[0] = {2000, 2, -30, 4, 5, 20, -9};

    dsp::SignalPath reused, fresh;
    reused.prepare(48000);
    vocal.fill(0.25f);
    keys.fill(0.125f);
    reused.process(tracks, actual.data(), frames, 1.0f, {}, {}, 1.0f);
    reused.prepare(rate);
    fresh.prepare(rate);

    float pcmError = 0;
    float detectorErrorDb = 0;
    for (std::size_t block = 0; block < 150; ++block) {
        vocal.fill(block < 50 ? 0.25f : 0.0f);
        for (std::size_t i = 0; i < frames; ++i) {
            const auto phase = 2 * std::numbers::pi * 2000 * (block * frames + i) / rate;
            keys[2 * i] = keys[2 * i + 1] = static_cast<float>(0.125 * std::sin(phase));
        }
        reused.process(tracks, actual.data(), frames, 1.0f, {}, {}, 1.0f);
        fresh.process(tracks, expected.data(), frames, 1.0f, {}, {}, 1.0f);
        for (std::size_t i = 0; i < actual.size(); ++i) {
            pcmError = std::max(pcmError, std::abs(actual[i] - expected[i]));
        }
        const float actualDb = reused.keysReductionFrame().unmaskDetector[0];
        const float expectedDb = fresh.keysReductionFrame().unmaskDetector[0];
        ASSERT_TRUE(std::isfinite(actualDb));
        ASSERT_TRUE(std::isfinite(expectedDb));
        detectorErrorDb = std::max(detectorErrorDb, std::abs(actualDb - expectedDb));
    }
    RecordProperty("max_abs_pcm_error", std::to_string(pcmError));
    RecordProperty("max_detector_error_db", std::to_string(detectorErrorDb));
    EXPECT_LE(pcmError, 2e-6f);
    EXPECT_LE(detectorErrorDb, 1e-5f);
}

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
void configureStyleTracks(std::vector<float> &sine, std::vector<dsp::SignalPathTrack> &tracks,
                          std::size_t n) {
    sine.assign(n * 2, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        const float v = std::sin(2.0f * 3.14159265f * 200.0f * static_cast<float>(i) / 48000.0f);
        sine[2 * i] = v;
        sine[2 * i + 1] = v;
    }

    tracks.assign(2, dsp::SignalPathTrack{});
    tracks[0].data = sine.data();
    tracks[0].channels = 2;
    tracks[0].numFrames = n;
    tracks[0].mix.gain = 1.0f;
    tracks[0].role = dsp::TrackRole::Vocal;
    tracks[0].dynamicEqBandCount = 1;
    tracks[0].dynamicEqBands[0].frequencyHz = 200.0f;
    tracks[0].dynamicEqBands[0].q = 2.0f;
    tracks[0].dynamicEqBands[0].thresholdDb = -5.0f;
    tracks[0].dynamicEqBands[0].ratio = 3.0f;
    tracks[0].dynamicEqBands[0].depthDb = -12.0f;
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
    tracks[1].unmaskBands[0].thresholdDb = -5.0f;
    tracks[1].unmaskBands[0].ratio = 3.0f;
    tracks[1].unmaskBands[0].maxReductionDb = -12.0f;
    tracks[1].unmaskBands[0].isActive = true;
}

void runStyleChain(float intensity, float &dynamicDb, float &unmaskDb, bool bypass = false) {
    constexpr std::size_t n = 4096;
    std::vector<float> sine;
    std::vector<dsp::SignalPathTrack> tracks;
    configureStyleTracks(sine, tracks, n);

    dsp::SignalPath sp;
    sp.prepare(48000.0);

    std::vector<float> out(n * 2, 0.0f);
    dsp::MasterLimiterParams lp{};
    dsp::SmartReverbParams rp{};
    rp.enabled = false;
    sp.process(tracks, out.data(), n, 1.0f, lp, rp, intensity, bypass);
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

TEST(SignalPathTest, StyleIntensityScalesActualDynamicReductionBeforeLimit) {
    constexpr std::size_t n = 4096;
    std::vector<float> sine;
    std::vector<dsp::SignalPathTrack> tracks;
    configureStyleTracks(sine, tracks, n);
    for (float &sample : sine) {
        sample *= 0.15f;
    }
    tracks[0].dynamicEqBands[0].thresholdDb = -21.0f;
    tracks[0].dynamicEqBands[0].ratio = 2.0f;
    tracks[0].dynamicEqBands[0].depthDb = -6.0f;
    tracks[1].unmaskBands[0].thresholdDb = -14.0f;
    tracks[1].unmaskBands[0].ratio = 2.0f;
    tracks[1].unmaskBands[0].maxReductionDb = -6.0f;

    const auto measure = [&](float intensity) {
        dsp::SignalPath path;
        path.prepare(48000.0);
        std::vector<float> output(n * 2);
        dsp::MasterLimiterParams limiter{};
        dsp::SmartReverbParams reverb{};
        reverb.enabled = false;
        path.process(tracks, output.data(), n, 1.0f, limiter, reverb, intensity);
        return std::pair{path.lastDynamicBandReductionDb(0), path.lastUnmaskReductionDb()};
    };

    const auto zero = measure(0.0f);
    const auto half = measure(0.5f);
    const auto nominal = measure(1.0f);
    const auto oneHalf = measure(1.5f);
    const auto doubled = measure(2.0f);
    EXPECT_FLOAT_EQ(zero.first, 0.0f);
    EXPECT_FLOAT_EQ(zero.second, 0.0f);
    EXPECT_NEAR(half.first, nominal.first * 0.5f, 0.1f);
    EXPECT_NEAR(oneHalf.first, nominal.first * 1.5f, 0.1f);
    EXPECT_NEAR(doubled.first, nominal.first * 2.0f, 0.1f);
    EXPECT_NEAR(half.second, nominal.second * 0.5f, 0.1f);
    EXPECT_NEAR(oneHalf.second, nominal.second * 1.5f, 0.1f);
    EXPECT_NEAR(doubled.second, nominal.second * 2.0f, 0.1f);
    EXPECT_GE(doubled.first, -6.0f);
    EXPECT_GE(doubled.second, -6.0f);
}

TEST(SignalPathTest, StyleIntensityScalesBoundedNominalGain) {
    constexpr std::size_t frames = 256;
    constexpr float threshold = -25.0f;
    constexpr float limit = -6.0f;
    std::array<float, frames * 2> vocal{}, keys{}, wet{}, dry{}, referencePcm{};
    std::array<dsp::SignalPathTrack, 2> tracks{};
    auto &[voice, synth] = tracks;
    voice.data = vocal.data();
    voice.numFrames = frames;
    voice.trackIndex = 0;
    voice.trackId = 1;
    voice.role = dsp::TrackRole::Vocal;
    voice.mix.pan = -1.0f;
    voice.dynamicEqBandCount = 1;
    voice.dynamicEqBands[0] = {1500, 2, threshold, 2, 1, 1000, limit};
    synth.data = keys.data();
    synth.numFrames = frames;
    synth.role = dsp::TrackRole::Keys;
    synth.trackIndex = 1;
    synth.mix.pan = 1.0f;
    synth.unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
    synth.unmaskBandCount = 1;
    synth.unmaskBands[0] = {1500, 2, threshold, 2, 1, 1000, limit};

    const auto detectors = [](const dsp::SignalPath &path) {
        return std::array{path.trackReductionFrame(0, 1).dynamicDetector[0],
                          path.keysReductionFrame().unmaskDetector[0]};
    };
    for (const float amplitude : {0.01f, 0.092f, 0.8f}) {
        SCOPED_TRACE(amplitude);
        for (std::size_t i = 0; i < frames; ++i) {
            const auto sine = std::sin(2 * std::numbers::pi * (i % 32) / 32);
            vocal[2 * i] = vocal[2 * i + 1] = static_cast<float>(amplitude * sine);
            keys[2 * i] = keys[2 * i + 1] = static_cast<float>(0.2 * sine);
        }

        dsp::SignalPath path, reference, dryPath;
        path.prepare(48000);
        reference.prepare(48000);
        dryPath.prepare(48000);
        dryPath.process(tracks, dry.data(), frames, 1, {}, {}, 0);
        for (const float intensity : {1.0f, 0.5f, 1.5f, 2.0f, 0.0f, 1.0f}) {
            SCOPED_TRACE(intensity);
            for (int b = 0; b < 90; ++b) {
                path.process(tracks, wet.data(), frames, 1, {}, {}, intensity);
                reference.process(tracks, referencePcm.data(), frames, 1, {}, {}, 1);
                EXPECT_EQ(detectors(path), detectors(reference)) << "block " << b;
            }
            ASSERT_EQ(path.styleAmount(), intensity);
            const auto level = detectors(path);
            const std::array applied{path.lastDynamicBandReductionDb(0),
                                     path.lastUnmaskBandReductionDb(0)};
            if (intensity == 0) {
                EXPECT_EQ(std::memcmp(wet.data(), dry.data(), sizeof wet), 0);
            }

            for (std::size_t channel = 0; channel < 2; ++channel) {
                SCOPED_TRACE(channel);
                ASSERT_TRUE(std::isfinite(level[channel]));
                const float raw = -0.5f * std::max(level[channel] - threshold, 0.0f);
                const float nominal = std::max(raw, limit);
                EXPECT_NEAR(applied[channel], std::max(nominal * intensity, limit), 0.001f);
                EXPECT_GE(applied[channel], limit);
                EXPECT_LE(applied[channel], 0);
                double inputEnergy = 0;
                double outputEnergy = 0;
                for (std::size_t i = channel; i < wet.size(); i += 2) {
                    ASSERT_TRUE(std::isfinite(wet[i]));
                    inputEnergy += dry[i] * dry[i];
                    outputEnergy += wet[i] * wet[i];
                }
                EXPECT_NEAR(10 * std::log10(outputEnergy / inputEnergy), applied[channel], 0.1);
            }
        }
    }
}

// Spec 014: the A/B bypass silences the whole style chain (Dynamic EQ, unmasking,
// SmartReverb) in one tap. It is a listening aid only: the saved intensity is not
// touched by the core, the bypass just targets a style amount of 0.
TEST(SignalPathTest, StyleBypassDisablesPresetCuts) {
    float dyn = 0.0f;
    float unm = 0.0f;

    runStyleChain(1.0f, dyn, unm, true);

    EXPECT_FLOAT_EQ(dyn, 0.0f);
    EXPECT_FLOAT_EQ(unm, 0.0f);
}

// The bypass is smoothed (one-pole 10 ms) so switching it cannot step the signal:
// the style amount approaches the target instead of jumping to it.
TEST(SignalPathTest, StyleBypassRampsInsteadOfStepping) {
    constexpr std::size_t n = 256;
    std::vector<float> sine;
    std::vector<dsp::SignalPathTrack> tracks;
    configureStyleTracks(sine, tracks, n);

    dsp::SignalPath sp;
    sp.prepare(48000.0);

    std::vector<float> out(n * 2, 0.0f);
    dsp::MasterLimiterParams lp{};
    dsp::SmartReverbParams rp{};
    rp.enabled = false;

    sp.process(tracks, out.data(), n, 1.0f, lp, rp, 1.0f, false);
    EXPECT_FLOAT_EQ(sp.styleAmount(), 1.0f);

    sp.process(tracks, out.data(), n, 1.0f, lp, rp, 1.0f, true);
    EXPECT_GT(sp.styleAmount(), 0.0f);
    EXPECT_LT(sp.styleAmount(), 1.0f);

    // The ramp converges to a full bypass.
    for (int i = 0; i < 20; ++i) {
        sp.process(tracks, out.data(), n, 1.0f, lp, rp, 1.0f, true);
    }
    EXPECT_FLOAT_EQ(sp.styleAmount(), 0.0f);
}

// The bypass belongs to the style chain only: the user's Channel EQ keeps working.
TEST(SignalPathTest, StyleBypassKeepsChannelEq) {
    constexpr std::size_t n = 512;
    std::vector<float> sine(n * 2, 0.0f);
    for (std::size_t i = 0; i < n; ++i) {
        const float v = std::sin(2.0f * 3.14159265f * 1000.0f * static_cast<float>(i) / 48000.0f);
        sine[2 * i] = v;
        sine[2 * i + 1] = v;
    }

    std::vector<dsp::SignalPathTrack> tracks(1);
    tracks[0].data = sine.data();
    tracks[0].channels = 2;
    tracks[0].numFrames = n;
    tracks[0].mix.gain = 1.0f;
    tracks[0].eqActive = true;
    tracks[0].eq.enabled = true;
    tracks[0].eq.midGainDb = -6.0f;
    tracks[0].eq.midFreqHz = 1000.0f;

    std::vector<float> outA(n * 2, 0.0f);
    std::vector<float> outB(n * 2, 0.0f);
    dsp::MasterLimiterParams lp{};
    dsp::SmartReverbParams rp{};
    rp.enabled = false;

    dsp::SignalPath spA;
    spA.prepare(48000.0);
    spA.process(tracks, outA.data(), n, 1.0f, lp, rp, 1.0f, false);

    dsp::SignalPath spB;
    spB.prepare(48000.0);
    spB.process(tracks, outB.data(), n, 1.0f, lp, rp, 1.0f, true);

    bool equal = true;
    for (std::size_t i = 0; i < outA.size(); ++i) {
        if (std::abs(outA[i] - outB[i]) > 1e-6f) {
            equal = false;
            break;
        }
    }
    EXPECT_TRUE(equal);
}

TEST(SignalPathTest, ChannelEqTransitionFollowsSlotOwnerAcrossReorderAndReuse) {
    constexpr std::size_t frames = 191;
    std::array<float, frames * 2> input{}, actual{}, expected{};
    std::array<dsp::SignalPathTrack, 2> tracks{};
    auto &eqTrack = tracks[0];
    eqTrack.trackIndex = 3;
    eqTrack.trackId = 12;
    eqTrack.channels = 2;
    eqTrack.data = input.data();
    eqTrack.numFrames = frames;
    eqTrack.mix.gain = 1.0f;
    eqTrack.eqActive = true;
    eqTrack.eq = {true, true, 100.0f, 3.0f, -6.0f, 1000.0f, -2.0f};
    tracks[1].trackIndex = 1;
    tracks[1].trackId = 13;
    tracks[1].mix.gain = 0.0f;

    dsp::SignalPath reordered;
    dsp::SignalPath reference;
    reordered.prepare(48000);
    reference.prepare(48000);
    const auto run = [&](bool reverse) {
        const std::array reversed{tracks[1], tracks[0]};
        reordered.process(reverse ? reversed : tracks, actual.data(), frames, 1.0f, {}, {});
        reference.process(std::span(tracks).first(1), expected.data(), frames, 1.0f, {}, {});
        EXPECT_EQ(actual, expected);
    };
    for (std::size_t i = 0; i < input.size(); ++i) {
        input[i] = 0.1f * static_cast<float>(std::sin(i * 0.13));
    }
    run(false);
    eqTrack.eq = {true, true, 250.0f, -5.0f, 8.0f, 2400.0f, 6.0f};
    run(true);
    run(false);

    // The old owner's cascade still has both history and a pending ramp.
    // A new owner with identical settings must start clean at the target.
    eqTrack.trackId = 14;
    reordered.process(tracks, actual.data(), frames, 1.0f, {}, {});
    dsp::SignalPath fresh;
    fresh.prepare(48000);
    fresh.process(std::span(tracks).first(1), expected.data(), frames, 1.0f, {}, {});
    EXPECT_EQ(actual, expected);
}

// The SmartReverb belongs to the style: the A/B bypass fades its wet to silence,
// while the plain master stereo reverb (Spec 009) keeps its level.
TEST(SignalPathTest, StyleBypassSilencesSmartReverbOnly) {
    constexpr std::size_t n = 4096;
    std::vector<float> impulse(n * 2, 0.0f);
    impulse[0] = 1.0f;
    impulse[1] = 1.0f;

    std::vector<dsp::SignalPathTrack> tracks(1);
    tracks[0].data = impulse.data();
    tracks[0].channels = 2;
    tracks[0].numFrames = n;
    tracks[0].mix.gain = 1.0f;
    tracks[0].reverbSend = 1.0f;

    dsp::MasterLimiterParams lp{};
    dsp::SmartReverbParams smart{};
    smart.enabled = true;
    smart.reverb.enabled = true;
    smart.reverb.roomSize = 0.5f;
    smart.reverb.returnGain = 0.5f;

    std::vector<float> outWet(n * 2, 0.0f);
    std::vector<float> outBypass(n * 2, 0.0f);

    dsp::SignalPath wet;
    wet.prepare(48000.0);
    wet.process(tracks, outWet.data(), n, 1.0f, lp, smart, 1.0f, false);

    dsp::SignalPath bypass;
    bypass.prepare(48000.0);
    bypass.process(tracks, outBypass.data(), n, 1.0f, lp, smart, 1.0f, true);

    float wetTail = 0.0f;
    float bypassTail = 0.0f;
    for (std::size_t i = 1000 * 2; i < outWet.size(); ++i) {
        wetTail += std::abs(outWet[i]);
        bypassTail += std::abs(outBypass[i]);
    }
    EXPECT_GT(wetTail, 1e-4f);
    EXPECT_LT(bypassTail, wetTail * 0.05f);

    // The master stereo reverb is not a style module: the bypass keeps it audible.
    dsp::SmartReverbParams stereo{};
    stereo.enabled = false;
    stereo.reverb.enabled = true;
    stereo.reverb.roomSize = 0.5f;
    stereo.reverb.returnGain = 0.5f;

    std::vector<float> outMaster(n * 2, 0.0f);
    dsp::SignalPath master;
    master.prepare(48000.0);
    master.process(tracks, outMaster.data(), n, 1.0f, lp, stereo, 1.0f, true);

    float masterTail = 0.0f;
    for (std::size_t i = 1000 * 2; i < outMaster.size(); ++i) {
        masterTail += std::abs(outMaster[i]);
    }
    EXPECT_GT(masterTail, 1e-4f);
}

namespace {

struct WetRampSection {
    std::size_t frames;
    float intensity;
    bool bypass = false;
};

// Measure each channel against its own unity wet PCM, removing the dry mix first.
std::vector<float> measureWetRamp(int rate, std::size_t block,
                                  std::span<const WetRampSection> sections) {
    auto ramp = std::make_unique<dsp::SignalPath>();
    auto unity = std::make_unique<dsp::SignalPath>();
    auto dry = std::make_unique<dsp::SignalPath>();
    ramp->prepare(rate);
    unity->prepare(rate);
    dry->prepare(rate);
    dsp::SmartReverbParams reverb{};
    reverb.enabled = true;
    reverb.reverb = {true, 0.5f, 0.45f, 1.0f, 0.5f};
    reverb.wetEqEnabled = false;
    reverb.duckingEnabled = false;
    std::vector<float> input(2 * block), rampPcm(2 * block), unityPcm(2 * block), dryPcm(2 * block);
    dsp::SignalPathTrack track{};
    track.data = input.data();
    track.channels = 2;
    track.reverbSend = 1.0f;
    const std::span tracks(&track, 1);
    std::vector<float> result;
    for (const auto &section : sections) {
        for (std::size_t offset = 0; offset < section.frames; offset += block) {
            const auto count = std::min(block, section.frames - offset);
            track.numFrames = count;
            for (std::size_t f = 0; f < count; ++f) {
                input[2 * f] = 0.25f;
                input[2 * f + 1] = 0.125f;
            }
            ramp->process(tracks, rampPcm.data(), count, 1.0f, {}, reverb, section.intensity,
                          section.bypass);
            // Disable SmartReverb without moving the unity path's ramp during the gap.
            auto reference = reverb;
            reference.enabled = !section.bypass;
            reference.reverb.enabled = !section.bypass;
            unity->process(tracks, unityPcm.data(), count, 1.0f, {}, reference);
            dry->process(tracks, dryPcm.data(), count, 1.0f, {}, {});
            float minimumWet = 1.0f;
            float maxBypassError = 0.0f;
            for (std::size_t i = 0; i < 2 * count; ++i) {
                const float wet = unityPcm[i] - dryPcm[i];
                if (section.bypass) {
                    maxBypassError = std::max(maxBypassError, std::abs(rampPcm[i] - dryPcm[i]));
                    result.push_back(0.0f);
                } else {
                    minimumWet = std::min(minimumWet, std::abs(wet));
                    result.push_back(wet != 0.0f ? (rampPcm[i] - dryPcm[i]) / wet : 0.0f);
                }
            }
            EXPECT_EQ(maxBypassError, 0.0f);
            // The reverb has not filled during the first section. All later
            // active frames must carry enough wet PCM to measure both channels.
            if (&section != sections.data() && !section.bypass) {
                EXPECT_GT(minimumWet, 0.001f);
            }
        }
    }
    return result;
}

} // namespace

TEST(SignalPathTest, ReverbWetRampUsesOneStepPerStereoFrame) {
    constexpr int rate = 48000;
    constexpr std::size_t warmup = rate;
    constexpr std::size_t frames = 4096;
    const std::array sections{WetRampSection{warmup, 1.0f}, WetRampSection{frames, 0.0f}};
    const auto gains = measureWetRamp(rate, frames, sections);
    double maxChannelDelta = 0.0;
    std::size_t crossing = 0;
    for (std::size_t frame = 1; frame <= frames; ++frame) {
        const auto i = 2 * (warmup + frame - 1);
        maxChannelDelta =
            std::max(maxChannelDelta, static_cast<double>(std::abs(gains[i] - gains[i + 1])));
        if (crossing == 0 && gains[i] <= std::exp(-1.0)) {
            crossing = frame;
        }
    }
    RecordProperty("first_L", std::to_string(gains[2 * warmup]));
    RecordProperty("first_R", std::to_string(gains[2 * warmup + 1]));
    RecordProperty("crossing_frames", static_cast<int>(crossing));
    RecordProperty("max_LR_delta", std::to_string(maxChannelDelta));
    EXPECT_LE(maxChannelDelta, 2e-5);
    // 1 - exp(-1) is 63.212% of the step. Allow one frame for discrete sampling
    // and float rounding when the threshold lands exactly on a sample.
    EXPECT_NEAR(static_cast<double>(crossing), rate * 0.010, 1.0);
}

TEST(SignalPathTest, ReverbWetRampRespectsSampleRateAndBlockPartition) {
    for (const int rate : {44100, 48000, 96000}) {
        const auto tau = static_cast<std::size_t>(rate / 100);
        const std::array sections{
            WetRampSection{static_cast<std::size_t>(rate), 1.0f},
            WetRampSection{3 * tau, 0.0f},
            WetRampSection{2 * tau, 1.0f},
            WetRampSection{tau, 1.0f, true},
            WetRampSection{3 * tau, 1.0f},
            WetRampSection{12 * tau, 0.5f},
        };
        const auto reference = measureWetRamp(rate, 128, sections);
        for (const std::size_t block : {128, 191, 256, 1024}) {
            SCOPED_TRACE(testing::Message() << "rate=" << rate << ", block=" << block);
            const auto gains = block == 128 ? reference : measureWetRamp(rate, block, sections);
            std::size_t offset = sections.front().frames;
            double start = 1.0;
            double maxPartitionError = 0.0;
            double maxEnvelopeError = 0.0;
            for (const auto &section : std::span(sections).subspan(1)) {
                const double target = section.bypass ? 0.0 : section.intensity;
                for (std::size_t frame = 1; frame <= section.frames; ++frame) {
                    const double expected =
                        target + (start - target) * std::exp(-static_cast<double>(frame) / tau);
                    for (std::size_t ch = 0; ch < 2; ++ch) {
                        const auto i = 2 * (offset + frame - 1) + ch;
                        maxPartitionError =
                            std::max(maxPartitionError,
                                     static_cast<double>(std::abs(gains[i] - reference[i])));
                        if (!section.bypass) {
                            maxEnvelopeError =
                                std::max(maxEnvelopeError, std::abs(gains[i] - expected));
                        }
                    }
                }
                start = target +
                        (start - target) * std::exp(-static_cast<double>(section.frames) / tau);
                offset += section.frames;
            }
            const auto label = std::to_string(rate) + "_" + std::to_string(block);
            RecordProperty("partition_" + label, std::to_string(maxPartitionError));
            RecordProperty("envelope_" + label, std::to_string(maxEnvelopeError));
            EXPECT_LE(maxPartitionError, 2e-5);
            // Near 0.5 at 96 kHz, float rounding in the recurrence can leave
            // about half an ULP / coefficient (2.9e-5) of residual gain.
            EXPECT_LE(maxEnvelopeError, 4e-5);
        }
    }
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

TEST(SignalPathTest, ReductionTelemetryMatchesAppliedChannelGain) {
    constexpr std::size_t n = 4096;
    std::vector<float> stereo(n * 2);
    for (std::size_t i = 0; i < n; ++i) {
        const float sine = std::sin(2.0f * 3.14159265f * 200.0f * static_cast<float>(i) / 48000.0f);
        stereo[2 * i] = 0.8f * sine;
        stereo[2 * i + 1] = 0.01f * sine;
    }
    dsp::SignalPath path;
    path.prepare(48000.0);
    dsp::SignalPathTrack vocal{};
    vocal.data = stereo.data();
    vocal.channels = 2;
    vocal.numFrames = n;
    vocal.trackIndex = 3;
    vocal.trackId = 41;
    vocal.role = dsp::TrackRole::Vocal;
    vocal.dynamicEqBandCount = 1;
    vocal.dynamicEqBands[0].frequencyHz = 200.0f;
    vocal.dynamicEqBands[0].q = 2.0f;
    vocal.dynamicEqBands[0].thresholdDb = -30.0f;
    vocal.dynamicEqBands[0].ratio = 4.0f;
    vocal.dynamicEqBands[0].depthDb = -12.0f;
    dsp::MasterLimiterParams limiter{};
    dsp::SmartReverbParams reverb{};
    reverb.enabled = false;
    std::vector<float> out(n * 2);
    path.process(std::span<const dsp::SignalPathTrack>(&vocal, 1), out.data(), n, 1.0f, limiter,
                 reverb);

    EXPECT_LT(path.lastDynamicBandReductionDb(0, 0), -1.0f);
    EXPECT_FLOAT_EQ(path.lastDynamicBandReductionDb(0, 1), 0.0f);
}

TEST(SignalPathTest, ReductionTelemetryBelongsToTrackIdentity) {
    constexpr std::size_t n = 4096;
    std::array<std::vector<float>, 2> pcm{std::vector<float>(n * 2), std::vector<float>(n * 2)};
    const float amplitudes[2][2] = {{0.8f, 0.01f}, {0.01f, 0.6f}};
    for (std::size_t track = 0; track < 2; ++track) {
        for (std::size_t i = 0; i < n; ++i) {
            const float sine =
                std::sin(2.0f * 3.14159265f * 200.0f * static_cast<float>(i) / 48000.0f);
            pcm[track][2 * i] = amplitudes[track][0] * sine;
            pcm[track][2 * i + 1] = amplitudes[track][1] * sine;
        }
    }

    dsp::SignalPath path;
    path.prepare(48000.0);
    std::array<dsp::SignalPathTrack, 2> vocals{};
    for (std::size_t i = 0; i < vocals.size(); ++i) {
        auto &vocal = vocals[i];
        vocal.data = pcm[i].data();
        vocal.channels = 2;
        vocal.numFrames = n;
        vocal.trackIndex = i + 2;
        vocal.trackId = 41 + i;
        vocal.role = dsp::TrackRole::Vocal;
        vocal.dynamicEqBandCount = 1;
        vocal.dynamicEqBands[0].frequencyHz = 200.0f;
        vocal.dynamicEqBands[0].q = 2.0f;
        vocal.dynamicEqBands[0].thresholdDb = -30.0f;
        vocal.dynamicEqBands[0].ratio = 4.0f;
        vocal.dynamicEqBands[0].depthDb = -12.0f;
    }
    dsp::MasterLimiterParams limiter{};
    dsp::SmartReverbParams reverb{};
    reverb.enabled = false;
    std::vector<float> out(n * 2);
    path.process(vocals, out.data(), n, 1.0f, limiter, reverb);

    const float aLeft = path.lastDynamicBandReductionDb(2, 41, 0, 0);
    const float aRight = path.lastDynamicBandReductionDb(2, 41, 0, 1);
    const float bLeft = path.lastDynamicBandReductionDb(3, 42, 0, 0);
    const float bRight = path.lastDynamicBandReductionDb(3, 42, 0, 1);
    EXPECT_NEAR(aLeft, -12.0f, 0.1f);
    EXPECT_FLOAT_EQ(aRight, 0.0f);
    EXPECT_FLOAT_EQ(bLeft, 0.0f);
    EXPECT_NEAR(bRight, -12.0f, 0.1f);

    // Reorder only the active input list. Stable slot/owner identity stays with each vocal.
    std::swap(vocals[0], vocals[1]);
    path.process(vocals, out.data(), n, 1.0f, limiter, reverb);
    EXPECT_NEAR(path.lastDynamicBandReductionDb(2, 41, 0, 0), -12.0f, 0.1f);
    EXPECT_FLOAT_EQ(path.lastDynamicBandReductionDb(2, 41, 0, 1), 0.0f);
    EXPECT_FLOAT_EQ(path.lastDynamicBandReductionDb(3, 42, 0, 0), 0.0f);
    EXPECT_NEAR(path.lastDynamicBandReductionDb(3, 42, 0, 1), -12.0f, 0.1f);

    // Mute/solo changes audibility, not the ownership of insert telemetry.
    vocals[0].mix.muted = true;
    path.process(vocals, out.data(), n, 1.0f, limiter, reverb);
    EXPECT_NEAR(path.lastDynamicBandReductionDb(3, 42, 0, 1), -12.0f, 0.1f);
    vocals[1].mix.solo = true;
    path.process(vocals, out.data(), n, 1.0f, limiter, reverb);
    EXPECT_NEAR(path.lastDynamicBandReductionDb(3, 42, 0, 1), -12.0f, 0.1f);
    EXPECT_NEAR(path.lastDynamicBandReductionDb(2, 41, 0, 0), -12.0f, 0.1f);
}

TEST(SignalPathTest, ReductionTelemetryDoesNotSurviveSlotReuse) {
    constexpr std::size_t n = 4096;
    std::vector<float> pcm(n * 2);
    for (std::size_t i = 0; i < n; ++i) {
        const float sine = std::sin(2.0f * 3.14159265f * 200.0f * static_cast<float>(i) / 48000.0f);
        pcm[2 * i] = 0.8f * sine;
        pcm[2 * i + 1] = 0.01f * sine;
    }
    dsp::SignalPath path;
    path.prepare(48000.0);
    dsp::SignalPathTrack vocal{};
    vocal.data = pcm.data();
    vocal.channels = 2;
    vocal.numFrames = n;
    vocal.trackIndex = 2;
    vocal.trackId = 41;
    vocal.role = dsp::TrackRole::Vocal;
    vocal.dynamicEqBandCount = 1;
    vocal.dynamicEqBands[0].frequencyHz = 200.0f;
    vocal.dynamicEqBands[0].q = 2.0f;
    vocal.dynamicEqBands[0].thresholdDb = -30.0f;
    vocal.dynamicEqBands[0].ratio = 4.0f;
    vocal.dynamicEqBands[0].depthDb = -12.0f;
    dsp::MasterLimiterParams limiter{};
    dsp::SmartReverbParams reverb{};
    reverb.enabled = false;
    std::vector<float> out(n * 2);
    path.process(std::span<const dsp::SignalPathTrack>(&vocal, 1), out.data(), n, 1.0f, limiter,
                 reverb);
    ASSERT_LT(path.lastDynamicBandReductionDb(2, 41, 0, 0), -1.0f);

    vocal.trackId = 99;
    std::fill(pcm.begin(), pcm.end(), 0.0f);
    path.process(std::span<const dsp::SignalPathTrack>(&vocal, 1), out.data(), n, 1.0f, limiter,
                 reverb);
    EXPECT_FLOAT_EQ(path.lastDynamicBandReductionDb(2, 99, 0, 0), 0.0f);
    EXPECT_FLOAT_EQ(path.lastDynamicBandReductionDb(2, 41, 0, 0), 0.0f);
}

namespace {
TEST(ReductionPublicationTest, ReductionPublicationRejectsStaleOwner) {
    dsp::ReductionPublication publication;
    const auto epoch = publication.epoch();
    dsp::ReductionFrame a{};
    a.trackIndex = 2;
    a.trackId = 41;
    a.dynamic[0] = -9.0F;
    publication.publish(epoch, a);
    dsp::ReductionFrame result{};
    ASSERT_TRUE(publication.read(2, 41, result));
    EXPECT_FLOAT_EQ(result.dynamic[0], -9.0F);

    dsp::ReductionFrame b{};
    b.trackIndex = 2;
    b.trackId = 42;
    publication.publish(epoch, b);
    a.dynamic[0] = -12.0F;
    publication.publish(epoch, a); // late old owner
    EXPECT_FALSE(publication.read(2, 41, result));
    ASSERT_TRUE(publication.read(2, 42, result));
    EXPECT_FLOAT_EQ(result.dynamic[0], 0.0F);
}

TEST(ReductionPublicationTest, ReductionPublicationRejectsStoppedEpoch) {
    dsp::ReductionPublication publication;
    const auto blockEpoch = publication.epoch(); // latched before processing starts
    dsp::ReductionFrame old{};
    old.trackIndex = 1;
    old.trackId = 7;
    old.dynamic[0] = -6.0F;
    publication.invalidate();             // Stop
    publication.publish(blockEpoch, old); // callback completes the old block
    dsp::ReductionFrame result{};
    EXPECT_FALSE(publication.read(1, 7, result));
    EXPECT_FLOAT_EQ(result.dynamic[0], 0.0F);

    const auto restartEpoch = publication.invalidate();
    old.epoch = restartEpoch;
    old.dynamic[0] = -3.0F;
    publication.publish(restartEpoch, old);
    ASSERT_TRUE(publication.read(1, 7, result));
    EXPECT_FLOAT_EQ(result.dynamic[0], -3.0F);
}

void configureStaticCarveTrack(std::vector<float> &keys, dsp::SignalPathTrack &track,
                               std::size_t n) {
    keys.resize(n * 2);
    for (std::size_t i = 0; i < n; ++i) {
        const float sample =
            std::sin(2.0f * 3.14159265f * 500.0f * static_cast<float>(i) / 48000.0f);
        keys[2 * i] = sample;
        keys[2 * i + 1] = sample;
    }
    track.data = keys.data();
    track.channels = 2;
    track.numFrames = n;
    track.mix.pan = -1.0f;
    track.role = dsp::TrackRole::Keys;
    track.unmaskMode = dsp::UnmaskingMode::StaticCarve;
    track.staticCarveBandCount = 1;
    track.staticCarveBands[0] = {500.0f, -3.0f, 2.0f, true};
}

void processStaticCarveBlocks(dsp::SignalPath &path, const dsp::SignalPathTrack &track,
                              std::vector<float> &out, int blocks, bool bypass = false,
                              float intensity = 1.0f) {
    const std::span<const dsp::SignalPathTrack> tracks(&track, 1);
    dsp::MasterLimiterParams limiter{};
    dsp::SmartReverbParams reverb{};
    reverb.enabled = false;
    for (int block = 0; block < blocks; ++block) {
        path.process(tracks, out.data(), track.numFrames, 1.0f, limiter, reverb, intensity, bypass);
    }
}
} // namespace

TEST(SignalPathTest, StaticCarveIntensitySweepPreservesState) {
    constexpr std::size_t frames = 256;
    constexpr int blocksPerStep = 24;
    constexpr float nominalGain = -4.0f; // Vintage Warmth's 900 Hz StaticCarve band.
    constexpr std::array sweep{0.5f, 1.0f, 1.5f, 2.0f, 1.0f, 0.5f, 1.0f, 0.0f, 1.0f};
    std::vector<float> keys;
    dsp::SignalPathTrack track{};
    configureStaticCarveTrack(keys, track, frames);
    track.staticCarveBands[0] = {900, nominalGain, 2, true};
    auto dryTrack = track;
    dryTrack.unmaskMode = dsp::UnmaskingMode::Off;
    dryTrack.staticCarveBandCount = 0;
    dsp::SignalPath live, dry;
    live.prepare(48000);
    dry.prepare(48000);
    dsp::BiquadFilter reference;
    std::vector<float> actual(keys.size()), expected(keys.size());
    std::size_t frame = 0;
    float amount = sweep.front();
    std::size_t step = 0;
    for (const float target : sweep) {
        SCOPED_TRACE(step);
        const float startAmount = amount;
        float peak = 0, boundaryPeak = 0;
        double squaredError = 0;
        int dryBlocks = 0;
        for (int block = 0; block < blocksPerStep; ++block) {
            for (std::size_t i = 0; i < frames; ++i, ++frame) {
                const float sample =
                    static_cast<float>(0.5 * std::sin(2 * std::numbers::pi * 900 * frame / 48000));
                keys[2 * i] = keys[2 * i + 1] = sample;
            }
            const double decay = std::exp(-(block + 1.0) * frames / (48000.0 * 0.010));
            amount = static_cast<float>(target + (startAmount - target) * decay);
            if (std::abs(amount - target) < 1e-4f) {
                amount = target;
            }
            const float gain = nominalGain * amount;
            processStaticCarveBlocks(live, track, actual, 1, false, target);
            EXPECT_NEAR(live.styleAmount(), amount, 5e-7f);
            EXPECT_NEAR(live.lastUnmaskBandReductionDb(0), gain, 2e-6f);
            if (block == 0) {
                RecordProperty("step" + std::to_string(step) + "_first_gain",
                               std::to_string(live.lastUnmaskBandReductionDb(0)));
            }

            processStaticCarveBlocks(dry, dryTrack, expected, 1);
            if (amount == 0.0f) {
                ++dryBlocks;
                EXPECT_EQ(
                    std::memcmp(actual.data(), expected.data(), actual.size() * sizeof(float)), 0);
            } else {
                reference.configure(dsp::BiquadType::Peaking, 48000, 900, 2, gain);
                reference.processStereoInPlace(expected.data(), frames);
            }
            boundaryPeak = std::max(boundaryPeak, std::abs(actual[0] - expected[0]));
            for (std::size_t i = 0; i < actual.size(); ++i) {
                const float error = actual[i] - expected[i];
                peak = std::max(peak, std::abs(error));
                squaredError += static_cast<double>(error) * error;
            }
        }
        const auto key = "step" + std::to_string(step++);
        RecordProperty(key + "_peak", testing::PrintToString(peak));
        RecordProperty(key + "_boundary_peak", testing::PrintToString(boundaryPeak));
        const double rms = std::sqrt(squaredError / (blocksPerStep * actual.size()));
        RecordProperty(key + "_rms", testing::PrintToString(rms));
        EXPECT_LE(peak, 2e-6f) << "Boundary peak: " << boundaryPeak << ", RMS: " << rms;
        EXPECT_EQ(live.styleAmount(), target);
        if (target == 0.0f) {
            EXPECT_GT(dryBlocks, 0);
            RecordProperty("bit_exact_dry_blocks", dryBlocks);
        }
    }

    // Offline mixdown accepts one intensity for the whole render.
    dsp::test::UniqueTempDirectory temp("static_carve_sweep");
    const auto source = temp.path() / "keys.wav";
    const auto destination = temp.path() / "mix.wav";
    std::vector<float> input(frames * 2 * 4);
    for (std::size_t i = 0; i < input.size() / 2; ++i) {
        const float sample =
            static_cast<float>(0.5 * std::sin(2 * std::numbers::pi * 900 * i / 48000));
        input[2 * i] = input[2 * i + 1] = sample;
    }
    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(source, 48000, 2, dsp::WavFormat::Float32));
    ASSERT_TRUE(writer.writeFrames(input.data(), input.size() / 2));
    ASSERT_TRUE(writer.close());
    dsp::MixdownTrackSpec clip{};
    clip.wavPath = source.string();
    clip.params = track.mix;
    clip.role = track.role;
    clip.unmaskMode = track.unmaskMode;
    clip.staticCarveBandCount = 1;
    clip.staticCarveBands[0] = track.staticCarveBands[0];
    track.trackIndex = clip.trackIndex;
    track.trackId = clip.trackId;
    for (const float intensity : {0.0f, 0.5f, 1.0f, 1.5f, 2.0f}) {
        SCOPED_TRACE(intensity);
        const auto result =
            dsp::exportMixToWav(std::span(&clip, 1), destination.string(), dsp::WavFormat::Float32,
                                1, frames, {}, {}, {}, {}, intensity);
        ASSERT_TRUE(result.ok) << result.error;
        ASSERT_EQ(result.framesWritten, input.size() / 2);
        dsp::WavReader reader;
        ASSERT_TRUE(reader.open(destination));
        ASSERT_EQ(reader.format(), dsp::WavFormat::Float32);
        std::vector<float> exported(input.size());
        ASSERT_EQ(reader.readFrames(exported.data(), result.framesWritten), result.framesWritten);
        live.reset();
        float parity = 0;
        for (std::size_t offset = 0; offset < input.size(); offset += actual.size()) {
            track.data = input.data() + offset;
            processStaticCarveBlocks(live, track, actual, 1, false, intensity);
            for (std::size_t i = 0; i < actual.size(); ++i) {
                parity = std::max(parity, std::abs(actual[i] - exported[offset + i]));
            }
        }
        RecordProperty("parity_" + std::to_string(static_cast<int>(100 * intensity)),
                       std::to_string(parity));
        EXPECT_LE(parity, 2e-6f);
    }
}

TEST(SignalPathTest, StaticCarveTelemetryReportsSettledAppliedGain) {
    constexpr std::size_t n = 960; // ten exact 500 Hz periods at 48 kHz
    std::vector<float> keys;
    dsp::SignalPathTrack track{};
    configureStaticCarveTrack(keys, track, n);
    dsp::SignalPath path;
    path.prepare(48000.0);
    std::vector<float> out(n * 2);

    processStaticCarveBlocks(path, track, out, 20);

    EXPECT_FLOAT_EQ(path.lastUnmaskBandReductionDb(0), -3.0f);
    double inputEnergy = 0.0;
    double outputEnergy = 0.0;
    for (std::size_t frame = 0; frame < n; ++frame) {
        inputEnergy += static_cast<double>(keys[2 * frame]) * keys[2 * frame];
        outputEnergy += static_cast<double>(out[2 * frame]) * out[2 * frame];
    }
    const float measuredGainDb = 10.0f * std::log10(static_cast<float>(outputEnergy / inputEnergy));
    EXPECT_NEAR(measuredGainDb, -3.0f, 0.01f);
}

TEST(SignalPathTest, StyleIntensityScalesStaticCarvePcmAndTelemetry) {
    constexpr std::size_t n = 960;
    for (const float intensity : {0.0f, 0.5f, 1.0f, 1.5f, 2.0f}) {
        std::vector<float> keys;
        dsp::SignalPathTrack track{};
        configureStaticCarveTrack(keys, track, n);
        track.staticCarveBands[0].gainDb = -4.0f;
        dsp::SignalPath path;
        path.prepare(48000.0);
        std::vector<float> out(n * 2);
        processStaticCarveBlocks(path, track, out, 20, false, intensity);
        double inputEnergy = 0.0;
        double outputEnergy = 0.0;
        for (std::size_t frame = 0; frame < n; ++frame) {
            inputEnergy += static_cast<double>(keys[2 * frame]) * keys[2 * frame];
            outputEnergy += static_cast<double>(out[2 * frame]) * out[2 * frame];
        }
        const float pcmGainDb = 10.0f * std::log10(static_cast<float>(outputEnergy / inputEnergy));
        const float expectedGainDb = -4.0f * intensity;
        EXPECT_NEAR(pcmGainDb, expectedGainDb, 0.02f);
        EXPECT_NEAR(path.lastUnmaskBandReductionDb(0), expectedGainDb, 1.0e-5f);
    }

    std::vector<float> keys;
    dsp::SignalPathTrack track{};
    configureStaticCarveTrack(keys, track, n);
    track.staticCarveBands[0].gainDb = -8.0f;
    dsp::SignalPath path;
    path.prepare(48000.0);
    std::vector<float> out(n * 2);
    processStaticCarveBlocks(path, track, out, 20, false, 2.0f);
    EXPECT_FLOAT_EQ(path.lastUnmaskBandReductionDb(0), -12.0f);
}

TEST(SignalPathTest, ReductionTelemetryClearsOnBypassAndStop) {
    constexpr std::size_t n = 960;
    std::vector<float> keys;
    dsp::SignalPathTrack track{};
    configureStaticCarveTrack(keys, track, n);
    dsp::SignalPath path;
    path.prepare(48000.0);
    std::vector<float> out(n * 2);

    processStaticCarveBlocks(path, track, out, 20, true);
    EXPECT_FLOAT_EQ(path.lastUnmaskBandReductionDb(0), 0.0f);
    processStaticCarveBlocks(path, track, out, 1);
    EXPECT_FLOAT_EQ(path.lastUnmaskBandReductionDb(0), -3.0f * path.styleAmount());
    EXPECT_NE(path.lastUnmaskBandReductionDb(0), -3.0f);
    processStaticCarveBlocks(path, track, out, 20);
    EXPECT_FLOAT_EQ(path.lastUnmaskBandReductionDb(0), -3.0f);
}

TEST(SignalPathTest, StaticCarveTelemetryClearsOnResetAndRestart) {
    constexpr std::size_t n = 960;
    std::vector<float> keys;
    dsp::SignalPathTrack track{};
    configureStaticCarveTrack(keys, track, n);
    dsp::SignalPath path;
    path.prepare(48000.0);
    std::vector<float> out(n * 2);

    processStaticCarveBlocks(path, track, out, 20);
    EXPECT_FLOAT_EQ(path.lastUnmaskBandReductionDb(0), -3.0f);
    path.reset();
    EXPECT_FLOAT_EQ(path.lastUnmaskBandReductionDb(0), 0.0f);
    EXPECT_FLOAT_EQ(path.lastDynamicBandReductionDb(0, 0), 0.0f);
    processStaticCarveBlocks(path, track, out, 1);
    EXPECT_FLOAT_EQ(path.lastUnmaskBandReductionDb(0), -3.0f);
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

namespace {

constexpr double kTestPi = 3.14159265358979323846;
constexpr double kTestSr = 48000.0;

// Continuous sine across block boundaries: a per-block generator would restart the
// phase and look like a discontinuity to the measurement.
void fillContinuousSine(std::vector<float> &buffer, double freqHz, double dbfs) {
    const double amp = std::pow(10.0, dbfs / 20.0);
    const std::size_t frames = buffer.size() / 2;
    for (std::size_t i = 0; i < frames; ++i) {
        const float s = static_cast<float>(
            amp * std::sin(2.0 * kTestPi * freqHz * static_cast<double>(i) / kTestSr));
        buffer[2 * i] = s;
        buffer[2 * i + 1] = s;
    }
}

void fillWhiteNoise(std::vector<float> &buffer, double dbfs, std::uint32_t seed) {
    // Uniform noise has a crest factor of sqrt(3); scale so its RMS equals dbfs.
    const double amp = std::pow(10.0, dbfs / 20.0) * std::sqrt(3.0);
    std::uint32_t state = seed;
    const std::size_t frames = buffer.size() / 2;
    for (std::size_t i = 0; i < frames; ++i) {
        state = state * 1664525u + 1013904223u;
        const float n =
            (static_cast<float>(state >> 8) / 8388607.5f - 1.0f) * static_cast<float>(amp);
        buffer[2 * i] = n;
        buffer[2 * i + 1] = n;
    }
}

// Fundamental amplitude of the left channel over the last blocks, measured by
// projection on the 1 kHz quadrature pair.
double measureFundamental(const std::vector<float> &interleaved, double freqHz) {
    const std::size_t frames = interleaved.size() / 2;
    double sSin = 0.0;
    double sCos = 0.0;
    for (std::size_t i = 0; i < frames; ++i) {
        const double phase = 2.0 * kTestPi * freqHz * static_cast<double>(i) / kTestSr;
        sSin += static_cast<double>(interleaved[2 * i]) * std::sin(phase);
        sCos += static_cast<double>(interleaved[2 * i]) * std::cos(phase);
    }
    return 2.0 * std::hypot(sSin, sCos) / static_cast<double>(frames);
}

double measureResidual(const std::vector<float> &interleaved, double freqHz) {
    const std::size_t frames = interleaved.size() / 2;
    double sSin = 0.0;
    double sCos = 0.0;
    for (std::size_t i = 0; i < frames; ++i) {
        const double phase = 2.0 * kTestPi * freqHz * static_cast<double>(i) / kTestSr;
        sSin += static_cast<double>(interleaved[2 * i]) * std::sin(phase);
        sCos += static_cast<double>(interleaved[2 * i]) * std::cos(phase);
    }
    const double aSin = 2.0 * sSin / static_cast<double>(frames);
    const double aCos = 2.0 * sCos / static_cast<double>(frames);
    double energy = 0.0;
    for (std::size_t i = 0; i < frames; ++i) {
        const double phase = 2.0 * kTestPi * freqHz * static_cast<double>(i) / kTestSr;
        const double fit = aSin * std::sin(phase) + aCos * std::cos(phase);
        const double r = static_cast<double>(interleaved[2 * i]) - fit;
        energy += r * r;
    }
    return std::sqrt(energy / static_cast<double>(frames));
}

} // namespace

// Item 1a: a +12 dB band on a pure sine must stay a pure sine at +12 dB. The biquad
// is linear, so any harmonic content here would mean a real defect in the path.
TEST(SignalPathTest, EqBoostKeepsSineCleanAndAddsTwelveDb) {
    constexpr std::size_t kBlock = 512;
    constexpr std::size_t kBlocks = 120;
    const std::size_t total = kBlock * kBlocks;
    std::vector<float> input(total * 2);
    fillContinuousSine(input, 1000.0, -18.0);

    auto run = [&](float midGainDb) {
        dsp::SignalPath sp;
        sp.prepare(kTestSr);
        dsp::SignalPathTrack track;
        track.data = input.data();
        track.channels = 2;
        track.numFrames = kBlock;
        track.mix.gain = 1.0f;
        track.mix.pan = 0.0f;
        track.eqActive = true;
        track.eq.enabled = true;
        track.eq.midGainDb = midGainDb;
        track.eq.midFreqHz = 1000.0f;
        dsp::MasterLimiterParams limiter{};
        dsp::SmartReverbParams reverb{};
        reverb.enabled = false;
        std::vector<float> blockOut(kBlock * 2);
        std::vector<float> measured;
        for (std::size_t b = 0; b < kBlocks; ++b) {
            track.data = input.data() + b * kBlock * 2;
            sp.process(std::span<const dsp::SignalPathTrack>(&track, 1), blockOut.data(), kBlock,
                       1.0f, limiter, reverb);
            if (b >= kBlocks - 20) {
                measured.insert(measured.end(), blockOut.begin(), blockOut.end());
            }
        }
        return std::make_pair(measureFundamental(measured, 1000.0),
                              measureResidual(measured, 1000.0));
    };

    const auto flat = run(0.0f);
    const auto boosted = run(12.0f);
    const double gainDb = 20.0 * std::log10(boosted.first / flat.first);
    EXPECT_NEAR(gainDb, 12.0, 0.1);
    // Residual is float32 noise for a linear biquad; a distorted sine would be far higher.
    EXPECT_LT(boosted.second / boosted.first, 1.0e-3);
}

// Item 1b: with a +12 dB band the limiter starts working around -9.3 dBFS input
// (center pan costs 3 dB); -6 dBFS is already 3 dB over full scale before it.
TEST(SignalPathTest, LimiterOnsetWithTwelveDbBoost) {
    constexpr std::size_t kBlock = 512;
    constexpr std::size_t kBlocks = 40;

    auto measure = [&](double inputDbfs, bool limiterEnabled) {
        std::vector<float> input(kBlock * 2);
        fillContinuousSine(input, 1000.0, inputDbfs);
        dsp::SignalPath sp;
        sp.prepare(kTestSr);
        dsp::SignalPathTrack track;
        track.data = input.data();
        track.channels = 2;
        track.numFrames = kBlock;
        track.mix.gain = 1.0f;
        track.mix.pan = 0.0f;
        track.eqActive = true;
        track.eq.enabled = true;
        track.eq.midGainDb = 12.0f;
        track.eq.midFreqHz = 1000.0f;
        dsp::MasterLimiterParams limiter{};
        limiter.enabled = limiterEnabled;
        limiter.ceilingDb = -0.3f;
        dsp::SmartReverbParams reverb{};
        reverb.enabled = false;
        std::vector<float> out(kBlock * 2);
        float peak = 0.0f;
        float minGr = 0.0f;
        for (std::size_t b = 0; b < kBlocks; ++b) {
            sp.process(std::span<const dsp::SignalPathTrack>(&track, 1), out.data(), kBlock, 1.0f,
                       limiter, reverb);
            if (b >= kBlocks - 10) {
                for (float v : out) {
                    peak = std::max(peak, std::abs(v));
                }
                minGr = std::min(minGr, sp.lastMasterGainReductionDb());
            }
        }
        return std::make_pair(peak, minGr);
    };

    const auto preLimited = measure(-6.0, false);
    const auto limited = measure(-6.0, true);
    EXPECT_GT(20.0 * std::log10(preLimited.first), 2.5); // about +3 dBFS before the limiter
    EXPECT_LE(limited.first, 0.967f);                    // ceiling -0.3 dBFS
    EXPECT_LT(limited.second, -3.0f);

    // Below the onset the limiter is transparent; 1.5 dB above it, it is not.
    EXPECT_FLOAT_EQ(measure(-10.0, true).second, 0.0f);
    EXPECT_LT(measure(-8.0, true).second, -1.0f);
}

// Item 1c: the dynamic band follows the sine, while the -60 dBFS noise floor alone
// never opens it.
TEST(SignalPathTest, DynamicDetectorFollowsSineNotNoise) {
    constexpr std::size_t kBlock = 512;
    constexpr std::size_t kBlocks = 120;

    auto run = [&](bool withSine, bool withNoise) {
        std::vector<float> sine(kBlock * 2, 0.0f);
        std::vector<float> noise(kBlock * 2, 0.0f);
        if (withSine) {
            fillContinuousSine(sine, 1000.0, -18.0);
        }
        if (withNoise) {
            fillWhiteNoise(noise, -60.0, 7u);
        }
        std::vector<float> input(kBlock * 2);
        for (std::size_t i = 0; i < input.size(); ++i) {
            input[i] = sine[i] + noise[i];
        }

        dsp::SignalPath sp;
        sp.prepare(kTestSr);
        dsp::SignalPathTrack track;
        track.data = input.data();
        track.channels = 2;
        track.numFrames = kBlock;
        track.mix.gain = 1.0f;
        track.role = dsp::TrackRole::Vocal;
        track.dynamicEqBandCount = 1;
        track.dynamicEqBands[0].frequencyHz = 1000.0f;
        track.dynamicEqBands[0].q = 2.0f;
        track.dynamicEqBands[0].thresholdDb = -30.0f;
        track.dynamicEqBands[0].ratio = 4.0f;
        track.dynamicEqBands[0].depthDb = -12.0f;
        track.dynamicEqBands[0].isActive = true;
        dsp::MasterLimiterParams limiter{};
        dsp::SmartReverbParams reverb{};
        reverb.enabled = false;
        std::vector<float> out(kBlock * 2);
        float minReduction = 0.0f;
        for (std::size_t b = 0; b < kBlocks; ++b) {
            sp.process(std::span<const dsp::SignalPathTrack>(&track, 1), out.data(), kBlock, 1.0f,
                       limiter, reverb);
            minReduction = std::min(minReduction, sp.lastDynamicBandReductionDb(0));
        }
        return minReduction;
    };

    EXPECT_FLOAT_EQ(run(false, true), 0.0f);
    EXPECT_LT(run(true, false), -1.0f);
    EXPECT_LT(run(true, true), -1.0f);
    EXPECT_NEAR(run(true, true), run(true, false), 0.5f);
}

TEST(SignalPathTest, DynamicDetectorTracksThroughZeroIntensity) {
    constexpr std::size_t kBlock = 256;
    constexpr std::size_t kWarmupBlocks = 40;
    constexpr std::size_t kTransitionBlocks = 20;
    std::vector<float> vocal(kBlock * 2);
    std::vector<float> keys(kBlock * 2, 0.2f);
    std::vector<float> out(kBlock * 2);
    fillContinuousSine(vocal, 1000.0, -12.0);
    dsp::SignalPath path;
    path.prepare(kTestSr);
    dsp::SignalPathTrack tracks[2]{};
    tracks[0].data = vocal.data();
    tracks[0].channels = 2;
    tracks[0].role = dsp::TrackRole::Vocal;
    tracks[0].dynamicEqBandCount = 1;
    tracks[0].dynamicEqBands[0].frequencyHz = 1000.0f;
    tracks[0].dynamicEqBands[0].thresholdDb = -30.0f;
    tracks[0].dynamicEqBands[0].ratio = 4.0f;
    tracks[0].dynamicEqBands[0].depthDb = -12.0f;
    tracks[1].data = keys.data();
    tracks[1].channels = 2;
    tracks[1].role = dsp::TrackRole::Keys;
    tracks[1].unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
    tracks[1].unmaskBandCount = 1;
    tracks[1].unmaskBands[0].frequencyHz = 1000.0f;
    tracks[1].unmaskBands[0].thresholdDb = -30.0f;
    tracks[1].unmaskBands[0].ratio = 4.0f;
    tracks[1].unmaskBands[0].maxReductionDb = -12.0f;
    dsp::MasterLimiterParams limiter{};
    dsp::SmartReverbParams reverb{};
    reverb.enabled = false;
    auto run = [&](float intensity, std::size_t blocks) {
        for (std::size_t b = 0; b < blocks; ++b) {
            path.process(tracks, out.data(), kBlock, 1.0f, limiter, reverb, intensity);
        }
    };
    run(1.0f, kWarmupBlocks);
    const float eqWarm = path.lastDynamicBandReductionDb(0);
    const float sideWarm = path.lastUnmaskReductionDb();
    ASSERT_LT(eqWarm, -1.0f);
    ASSERT_LT(sideWarm, -1.0f);

    for (const float intensity : {0.5f, 1.5f, 2.0f, 1.0f}) {
        run(intensity, kTransitionBlocks);
    }
    EXPECT_NEAR(path.lastDynamicBandReductionDb(0), eqWarm, 0.75f);
    EXPECT_NEAR(path.lastUnmaskReductionDb(), sideWarm, 0.75f);

    run(0.0f, kTransitionBlocks);
    EXPECT_NEAR(path.lastDynamicBandReductionDb(0), 0.0f, 1e-4f);
    EXPECT_NEAR(path.lastUnmaskReductionDb(), 0.0f, 1e-4f);

    // Exercise detector release below threshold, then its attack back above threshold
    // while stylized gain is zero. The renewed reduction must follow live input.
    std::fill(vocal.begin(), vocal.end(), 0.0f);
    run(0.0f, kTransitionBlocks);
    fillContinuousSine(vocal, 1000.0, -12.0);
    run(0.0f, kTransitionBlocks);
    run(1.0f, kTransitionBlocks);
    EXPECT_NEAR(path.lastDynamicBandReductionDb(0), eqWarm, 0.75f);
    EXPECT_NEAR(path.lastUnmaskReductionDb(), sideWarm, 0.75f);
}

TEST(SignalPathTest, DetectorTelemetryMatchesThresholdInput) {
    constexpr std::size_t frames = 240;
    constexpr float frequency = 1000.0f;
    constexpr float threshold = -30.0f;
    constexpr float limit = -3.0f;
    constexpr float attackMs = 5.0f;
    constexpr float releaseMs = 50.0f;
    const float attack = 1.0f - std::exp(-1.0f / (attackMs * 0.001f * 48000.0f));
    const float release = 1.0f - std::exp(-1.0f / (releaseMs * 0.001f * 48000.0f));
    for (const float peakDb : {-40.0f, -12.0f}) {
        SCOPED_TRACE(peakDb);
        std::vector<float> vocal(frames * 2), keys(frames * 2), out(frames * 2);
        fillContinuousSine(vocal, frequency, peakDb);
        fillContinuousSine(keys, frequency, -14.0);
        for (std::size_t i = 1; i < vocal.size(); i += 2) {
            vocal[i] *= 1.5f; // The shared key must follow R, unlike the L insert.
        }
        std::array<dsp::SignalPathTrack, 2> tracks{};
        auto &voice = tracks[0];
        voice.data = vocal.data();
        voice.trackIndex = 2;
        voice.trackId = 41;
        voice.role = dsp::TrackRole::Vocal;
        voice.dynamicEqBandCount = 1;
        auto &eq = voice.dynamicEqBands[0];
        eq.frequencyHz = frequency;
        eq.q = 2.0f;
        eq.thresholdDb = threshold;
        eq.ratio = 4.0f;
        eq.depthDb = limit;
        eq.attackMs = attackMs;
        eq.releaseMs = releaseMs;
        auto &bus = tracks[1];
        bus.data = keys.data();
        bus.role = dsp::TrackRole::Keys;
        bus.unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
        bus.unmaskBandCount = 1;
        bus.unmaskBands[0] = {frequency, 2.0f, threshold, 4.0f, attackMs, releaseMs, limit};

        dsp::SignalPath path;
        path.prepare(kTestSr);
        dsp::ReductionPublication publication;
        dsp::BiquadFilter detector;
        detector.configure(dsp::BiquadType::BandPass, kTestSr, frequency, eq.q, 0.0);
        float eqEnvelope = 0.0f;
        float keyEnvelope = 0.0f;
        const auto step = [&](float &envelope, float level) {
            envelope += (level > envelope ? attack : release) * (level - envelope);
        };
        for (float intensity : {1.0f, 0.0f, 2.0f}) {
            for (int block = 0; block < 100; ++block) {
                path.process(tracks, out.data(), frames, 1.0f, {}, {}, intensity);
                // Independent comparator-input reference: band-pass + envelope for
                // the insert, max(|L|, |R|) + envelope for the shared Vocal key.
                for (std::size_t i = 0; i < vocal.size(); i += 2) {
                    float sample = vocal[i];
                    detector.processMonoInPlace(&sample, 1);
                    step(eqEnvelope, std::fabs(sample));
                    step(keyEnvelope, std::max(std::fabs(vocal[i]), std::fabs(vocal[i + 1])));
                }
            }
            publication.publish(publication.epoch(), path.trackReductionFrame(2, 41));
            publication.publish(publication.epoch(), path.keysReductionFrame());
            dsp::ReductionFrame insert{}, unmask{};
            ASSERT_TRUE(publication.read(2, 41, insert));
            ASSERT_TRUE(publication.read(dsp::ReductionPublication::kKeysBusSlot, 0, unmask));
            EXPECT_NEAR(insert.dynamicDetector[0], 20.0f * std::log10(eqEnvelope), 1e-5f);
            EXPECT_NEAR(unmask.unmaskDetector[0], 20.0f * std::log10(keyEnvelope), 1e-5f);
            if (intensity == 1.0f) {
                const std::string suffix = peakDb < threshold ? "_below" : "_above";
                RecordProperty("dynamic_detector" + suffix,
                               std::to_string(insert.dynamicDetector[0]));
                RecordProperty("sidechain_detector" + suffix,
                               std::to_string(unmask.unmaskDetector[0]));
            }
            if (peakDb < threshold) {
                EXPECT_LT(insert.dynamicDetector[0], threshold);
                EXPECT_LT(unmask.unmaskDetector[0], threshold);
            } else {
                EXPECT_GT(insert.dynamicDetector[0], threshold);
                EXPECT_GT(unmask.unmaskDetector[0], threshold);
            }
            const float gain = peakDb < threshold || intensity == 0.0f ? 0.0f : limit;
            EXPECT_FLOAT_EQ(insert.dynamic[0], gain);
            EXPECT_FLOAT_EQ(unmask.unmask[0], gain);
        }
        std::fill(vocal.begin(), vocal.end(), 0.0f);
        path.reset();
        path.process(tracks, out.data(), frames, 1.0f, {}, {});
        EXPECT_FLOAT_EQ(path.trackReductionFrame(2, 41).dynamicDetector[0], -120.0f);
        EXPECT_FLOAT_EQ(path.keysReductionFrame().unmaskDetector[0], -120.0f);
        bus.unmaskMode = dsp::UnmaskingMode::StaticCarve;
        bus.staticCarveBandCount = 1;
        bus.staticCarveBands[0] = {frequency, limit, 2.0f, true};
        path.process(tracks, out.data(), frames, 1.0f, {}, {});
        EXPECT_TRUE(std::isnan(path.keysReductionFrame().unmaskDetector[0]));
        EXPECT_FLOAT_EQ(path.keysReductionFrame().unmask[0], limit);
    }
}

TEST(SignalPathTest, DetectorTelemetryRespectsTrackIdentityAndEpoch) {
    constexpr std::size_t frames = 240;
    constexpr auto right = dsp::DynamicBiquadEQ::kMaxBands;
    std::vector<float> a(frames * 2), b(frames * 2), out(frames * 2);
    fillContinuousSine(a, 1000.0, -12.0);
    fillContinuousSine(b, 1000.0, -18.0);
    for (std::size_t i = 0; i < a.size(); i += 2) {
        a[i + 1] *= 0.25f;
        b[i] *= 0.5f;
    }
    std::array<dsp::SignalPathTrack, 2> tracks{};
    for (auto &track : tracks) {
        track.role = dsp::TrackRole::Vocal;
        track.dynamicEqBandCount = 1;
        track.dynamicEqBands[0].frequencyHz = 1000.0f;
        track.dynamicEqBands[0].q = 2.0f;
    }
    tracks[0].data = a.data();
    tracks[0].trackIndex = 2;
    tracks[0].trackId = 41;
    tracks[1].data = b.data();
    tracks[1].trackIndex = 5;
    tracks[1].trackId = 42;
    dsp::SignalPath path;
    path.prepare(kTestSr);
    dsp::ReductionPublication publication;
    const auto epoch = publication.epoch();
    auto process = [&](std::span<const dsp::SignalPathTrack> active) {
        for (int block = 0; block < 100; ++block) {
            path.process(active, out.data(), frames, 1.0f, {}, {});
        }
    };
    process(tracks);
    const auto old = path.trackReductionFrame(2, 41);
    publication.publish(epoch, old);
    publication.publish(epoch, path.trackReductionFrame(5, 42));
    dsp::ReductionFrame result{};
    ASSERT_TRUE(publication.read(2, 41, result));
    EXPECT_NEAR(result.dynamicDetector[0] - result.dynamicDetector[right], 12.0412f, 1e-4f);
    ASSERT_TRUE(publication.read(5, 42, result));
    EXPECT_NEAR(result.dynamicDetector[right] - result.dynamicDetector[0], 6.0206f, 1e-4f);

    std::swap(tracks[0], tracks[1]);
    process(std::span(tracks).first(1)); // slot 5 moved to active index 0; slot 2 left
    publication.publish(epoch, path.trackReductionFrame(2, 41));
    publication.publish(epoch, path.trackReductionFrame(5, 42));
    EXPECT_FALSE(publication.read(2, 41, result));
    ASSERT_TRUE(publication.read(5, 42, result));
    const float formerRight = result.dynamicDetector[right];

    tracks[0].trackIndex = 2;
    tracks[0].trackId = 43;
    process(std::span(tracks).first(1));
    const auto replacement = path.trackReductionFrame(2, 43);
    publication.publish(epoch, replacement);
    publication.publish(epoch, old);
    EXPECT_FALSE(publication.read(2, 41, result));
    ASSERT_TRUE(publication.read(2, 43, result));
    EXPECT_NEAR(result.dynamicDetector[right], formerRight, 1e-5f);
    EXPECT_TRUE(std::isnan(result.dynamicDetector[1]));

    publication.invalidate(); // Stop
    EXPECT_FALSE(publication.read(2, 43, result));
    const auto restart = publication.invalidate();
    publication.publish(epoch, replacement);
    EXPECT_FALSE(publication.read(2, 43, result));
    path.reset();
    process(std::span(tracks).first(1));
    publication.publish(restart, path.trackReductionFrame(2, 43));
    ASSERT_TRUE(publication.read(2, 43, result));
    EXPECT_EQ(result.epoch, restart);
    EXPECT_NEAR(result.dynamicDetector[right], formerRight, 1e-5f);
    EXPECT_TRUE(std::isnan(result.dynamicDetector[1]));
}

namespace {
constexpr std::size_t kVocalFrames = 256;
constexpr int kVocalWarmBlocks = 48;
constexpr int kVocalPauseBlocks = 48; // 256 ms, over six 40 ms release constants.
using VocalBlock = std::array<float, kVocalFrames * 2>;

VocalBlock vocalSine(int block, float amplitude) {
    VocalBlock pcm{};
    for (std::size_t f = 0; f < kVocalFrames; ++f) {
        const double phase = 2.0 * kTestPi * 1000.0 * (block * kVocalFrames + f) / kTestSr;
        pcm[2 * f] = amplitude * static_cast<float>(std::sin(phase));
        pcm[2 * f + 1] = pcm[2 * f] * 0.5f;
    }
    return pcm;
}

dsp::SignalPathTrack vocalTrack() {
    dsp::SignalPathTrack track{};
    track.trackIndex = 2;
    track.trackId = 41;
    track.role = dsp::TrackRole::Vocal;
    track.dynamicEqBandCount = 1;
    auto &band = track.dynamicEqBands[0];
    band.frequencyHz = 1000.0f;
    band.thresholdDb = -35.0f;
    band.ratio = 4.0f;
    band.depthDb = -16.0f;
    band.attackMs = 5.0f;
    band.releaseMs = 40.0f;
    return track;
}

class VocalPauseComparison {
  public:
    VocalPauseComparison() { path.prepare(kTestSr); }

    void process(const VocalBlock &pcm, float target, bool hasClip = true) {
        if (!primed) {
            scale = target;
            primed = true;
        } else {
            scale += (target - scale) *
                     (1.0f - std::exp(-static_cast<float>(kVocalFrames / kTestSr) / 0.010f));
            if (std::abs(target - scale) < 1.0e-4f) {
                scale = target;
            }
        }
        track.data = pcm.data();
        const std::span tracks(&track, hasClip ? 1u : 0u);
        path.process(tracks, output.data(), kVocalFrames, 1.0f, {}, {}, target);
        auto band = track.dynamicEqBands[0];
        band.reductionScale = scale;
        reference.updateBands(&band, 1);
        expected = pcm;
        reference.processStereoInPlace(expected.data(), kVocalFrames);
        frame = path.trackReductionFrame(track.trackIndex, track.trackId);
    }

    void compareDetector() const {
        ASSERT_TRUE(frame.valid);
        for (std::size_t ch = 0; ch < 2; ++ch) {
            EXPECT_NEAR(frame.dynamicDetector[ch * dsp::DynamicBiquadEQ::kMaxBands],
                        reference.lastBandDetectorDb(0, ch), 1e-5f);
        }
    }

    void compareOutput(const VocalBlock &pcm, bool dry) const {
        float maxError = 0.0f;
        for (std::size_t i = 0; i < pcm.size(); ++i) {
            maxError = std::max(maxError, std::abs(output[i] - pcm[i] * std::sqrt(0.5f)));
        }
        EXPECT_LE(maxError, 1e-7f);
        for (std::size_t ch = 0; ch < 2; ++ch) {
            EXPECT_NEAR(frame.dynamic[ch * dsp::DynamicBiquadEQ::kMaxBands],
                        dry ? 0.0f : reference.lastBandReductionDb(0, ch), 1e-5f);
        }
    }

    dsp::SignalPath path;
    dsp::SignalPathTrack track = vocalTrack();
    dsp::DynamicBiquadEQ reference;
    VocalBlock output{}, expected{};
    dsp::ReductionFrame frame{};
    float scale = 0.0f;
    bool primed = false;
};
} // namespace

TEST(SignalPathTest, VocalDetectorReleasesDuringQuietBlocks) {
    for (const float intensity : {0.0f, 1.0f}) {
        for (const float quietAmplitude : {0.0f, 0.002f}) {
            SCOPED_TRACE(::testing::Message() << intensity << ", " << quietAmplitude);
            VocalPauseComparison run;
            const auto record = [&](const std::string &stage) {
                for (std::size_t ch = 0; ch < 2; ++ch) {
                    const auto index = ch * dsp::DynamicBiquadEQ::kMaxBands;
                    const std::string key = stage + (intensity == 0.0f ? "_zero" : "_full") +
                                            (quietAmplitude == 0.0f ? "_silence" : "_quiet") +
                                            (ch == 0 ? "_L" : "_R");
                    RecordProperty(key + "_det", std::to_string(run.frame.dynamicDetector[index]));
                    RecordProperty(key + "_ref_det",
                                   std::to_string(run.reference.lastBandDetectorDb(0, ch)));
                    RecordProperty(key + "_gain", std::to_string(run.frame.dynamic[index]));
                    RecordProperty(key + "_ref_gain",
                                   std::to_string(run.reference.lastBandReductionDb(0, ch)));
                    RecordProperty(key + "_pcm", std::to_string(run.output[14 + ch]));
                    RecordProperty(key + "_ref_pcm",
                                   std::to_string(run.expected[14 + ch] * std::sqrt(0.5f)));
                }
            };
            for (int b = 0; b < kVocalWarmBlocks; ++b) {
                run.process(vocalSine(b, 0.5f), 1.0f);
            }
            record("warm");
            run.compareDetector();
            EXPECT_LT(run.frame.dynamic[0], -10.0f);
            for (int b = 0; b < kVocalPauseBlocks; ++b) {
                const auto quiet = vocalSine(b + kVocalWarmBlocks, quietAmplitude);
                run.process(quiet, intensity);
                run.compareOutput(quiet, true);
            }
            record("pause");
            run.compareDetector();
            run.process(vocalSine(kVocalWarmBlocks + kVocalPauseBlocks, 0.01f), intensity);
            record("first_weak");
            run.compareDetector();
            run.compareOutput(run.expected, false);
            run.process(vocalSine(kVocalWarmBlocks + kVocalPauseBlocks + 1, 0.01f), 1.0f);
            record("first_full_target");
            run.compareDetector();
            run.compareOutput(run.expected, false);
        }
    }
}

TEST(SignalPathTest, VocalDetectorDoesNotCarryStaleReductionIntoNextPhrase) {
    dsp::test::UniqueTempDirectory temp("vocal_detector_pause");
    const auto loudFile = temp.path() / "loud.wav";
    const auto weakFile = temp.path() / "weak.wav";
    const auto exportedFile = temp.path() / "export.wav";
    dsp::WavWriter loud, weak;
    ASSERT_TRUE(loud.open(loudFile, 48000, 2, dsp::WavFormat::Float32));
    ASSERT_TRUE(weak.open(weakFile, 48000, 2, dsp::WavFormat::Float32));

    VocalPauseComparison run;
    std::vector<float> live;
    const auto append = [&] { live.insert(live.end(), run.output.begin(), run.output.end()); };
    for (int b = 0; b < kVocalWarmBlocks; ++b) {
        const auto pcm = vocalSine(b, 0.5f);
        ASSERT_TRUE(loud.writeFrames(pcm.data(), kVocalFrames));
        run.process(pcm, 1.0f);
        append();
    }
    ASSERT_TRUE(loud.close());
    constexpr int phraseStart = kVocalWarmBlocks + kVocalPauseBlocks;
    for (int b = kVocalWarmBlocks; b < phraseStart; ++b) {
        run.process({}, 1.0f, false);
        EXPECT_FALSE(run.frame.valid);
        append();
    }
    for (int b = phraseStart; b < phraseStart + 2; ++b) {
        const auto pcm = vocalSine(b, 0.01f);
        ASSERT_TRUE(weak.writeFrames(pcm.data(), kVocalFrames));
        run.process(pcm, 1.0f);
        run.compareDetector();
        run.compareOutput(run.expected, false);
        EXPECT_FLOAT_EQ(run.frame.dynamic[0], 0.0f);
        EXPECT_FLOAT_EQ(run.frame.dynamic[dsp::DynamicBiquadEQ::kMaxBands], 0.0f);
        EXPECT_FALSE(
            run.path.trackReductionFrame(run.track.trackIndex, run.track.trackId + 1).valid);
        append();
    }
    ASSERT_TRUE(weak.close());

    std::array<dsp::MixdownTrackSpec, 2> clips{};
    for (auto &clip : clips) {
        clip.trackIndex = run.track.trackIndex;
        clip.trackId = run.track.trackId;
        clip.role = run.track.role;
        clip.dynamicEqBandCount = 1;
        clip.dynamicEqBands[0] = run.track.dynamicEqBands[0];
    }
    clips[0].wavPath = loudFile.string();
    clips[1].wavPath = weakFile.string();
    clips[1].startFrame = phraseStart * kVocalFrames;
    const auto result = dsp::exportMixToWav(clips, exportedFile.string(), dsp::WavFormat::Float32,
                                            1.0f, kVocalFrames);
    ASSERT_TRUE(result.ok) << result.error;
    ASSERT_EQ(result.framesWritten * 2, live.size());
    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(exportedFile));
    ASSERT_EQ(reader.format(), dsp::WavFormat::Float32);
    std::vector<float> exported(live.size());
    ASSERT_EQ(reader.readFrames(exported.data(), result.framesWritten), result.framesWritten);
    EXPECT_EQ(live, exported);

    // Reusing the slot with a different identity must start from a fresh detector.
    const auto pcm = vocalSine(phraseStart + 2, 0.01f);
    const auto previousId = run.track.trackId++;
    VocalPauseComparison fresh;
    fresh.track.trackId = run.track.trackId;
    fresh.process(pcm, 1.0f);
    run.process(pcm, 1.0f);
    EXPECT_EQ(run.frame.dynamicDetector[0], fresh.frame.dynamicDetector[0]);
    EXPECT_EQ(run.frame.dynamicDetector[dsp::DynamicBiquadEQ::kMaxBands],
              fresh.frame.dynamicDetector[dsp::DynamicBiquadEQ::kMaxBands]);
    EXPECT_FALSE(run.path.trackReductionFrame(run.track.trackIndex, previousId).valid);
}

TEST(SignalPathTest, ZeroStyleIntensityMatchesDryAndFloat32Export) {
    constexpr std::size_t frames = kVocalFrames;
    dsp::test::UniqueTempDirectory temp("zero_style");
    const auto source = temp.path() / "source.wav";
    const auto destination = temp.path() / "mix.wav";
    const auto tone = vocalSine(0, 0.25f);
    const VocalBlock silence{};
    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(source, 48000, 2, dsp::WavFormat::Float32));
    ASSERT_TRUE(writer.writeFrames(tone.data(), frames));
    ASSERT_TRUE(writer.writeFrames(silence.data(), frames));
    ASSERT_TRUE(writer.close());

    for (const auto mode :
         {dsp::UnmaskingMode::SidechainDynamic, dsp::UnmaskingMode::StaticCarve}) {
        SCOPED_TRACE(static_cast<int>(mode));
        auto vocal = vocalTrack();
        vocal.data = tone.data();
        vocal.numFrames = frames;
        auto keys = vocal;
        keys.trackIndex = vocal.trackIndex + 1;
        keys.trackId = vocal.trackId + 1;
        keys.role = dsp::TrackRole::Keys;
        keys.dynamicEqBandCount = 0;
        keys.unmaskMode = mode;
        keys.staticCarveBandCount = mode == dsp::UnmaskingMode::StaticCarve ? 1 : 0;
        keys.unmaskBandCount = mode == dsp::UnmaskingMode::SidechainDynamic ? 1 : 0;
        keys.staticCarveBands[0] = {1000, -4, 2, true};
        keys.unmaskBands[0] = {1000, 2, -35, 4, 2, 50, -12};
        std::array tracks{vocal, keys};
        auto dryTracks = tracks;
        dryTracks[0].dynamicEqBandCount = 0;
        dryTracks[1].unmaskMode = dsp::UnmaskingMode::Off;
        dryTracks[1].staticCarveBandCount = 0;
        dryTracks[1].unmaskBandCount = 0;

        dsp::SignalPath live, dry, exportReference;
        for (auto *path : {&live, &dry, &exportReference}) {
            path->prepare(48000);
        }
        VocalBlock wet{}, expected{};
        for (int b = 0; b < 24; ++b) {
            live.process(tracks, wet.data(), frames, 1, {}, {}, 1);
        }
        EXPECT_LT(live.lastUnmaskBandReductionDb(0), 0);
        live.process(tracks, wet.data(), frames, 1, {}, {}, 0);
        EXPECT_GT(live.styleAmount(), 0);
        EXPECT_LT(live.styleAmount(), 1);
        for (int b = 0; b < 24; ++b) {
            live.process(tracks, wet.data(), frames, 1, {}, {}, 0);
        }
        ASSERT_EQ(live.styleAmount(), 0);
        std::vector<float> liveAtZero;
        for (const auto *input : {&tone, &silence}) {
            for (auto *pair : {&tracks, &dryTracks}) {
                for (auto &track : *pair) {
                    track.data = input->data();
                }
            }
            dry.process(dryTracks, expected.data(), frames, 1, {}, {}, 0);
            live.process(tracks, wet.data(), frames, 1, {}, {}, 0);
            EXPECT_EQ(wet, expected);
            EXPECT_EQ(live.lastUnmaskBandReductionDb(0), 0);
            EXPECT_EQ(live.lastDynamicBandReductionDb(vocal.trackIndex, 0), 0);
            exportReference.process(tracks, wet.data(), frames, 1, {}, {}, 0);
            EXPECT_EQ(wet, expected);
            liveAtZero.insert(liveAtZero.end(), wet.begin(), wet.end());
        }
        tracks = {vocal, keys};
        live.process(tracks, wet.data(), frames, 1, {}, {}, 1);
        EXPECT_GT(live.styleAmount(), 0);
        EXPECT_LT(live.styleAmount(), 1);
        EXPECT_LT(live.lastUnmaskBandReductionDb(0), 0);

        std::array<dsp::MixdownTrackSpec, 2> clips{};
        for (std::size_t i = 0; i < clips.size(); ++i) {
            const auto &track = tracks[i];
            auto &clip = clips[i];
            clip.wavPath = source.string();
            clip.trackIndex = track.trackIndex;
            clip.trackId = track.trackId;
            clip.role = track.role;
            clip.params = track.mix;
            clip.dynamicEqBandCount = track.dynamicEqBandCount;
            clip.dynamicEqBands[0] = track.dynamicEqBands[0];
            clip.unmaskMode = track.unmaskMode;
            clip.staticCarveBandCount = track.staticCarveBandCount;
            clip.staticCarveBands[0] = track.staticCarveBands[0];
            clip.unmaskBandCount = track.unmaskBandCount;
            clip.unmaskBands[0] = track.unmaskBands[0];
        }
        const auto result = dsp::exportMixToWav(
            clips, destination.string(), dsp::WavFormat::Float32, 1, frames, {}, {}, {}, {}, 0);
        ASSERT_TRUE(result.ok) << result.error;
        ASSERT_EQ(result.framesWritten * 2, liveAtZero.size());
        dsp::WavReader reader;
        ASSERT_TRUE(reader.open(destination));
        ASSERT_EQ(reader.format(), dsp::WavFormat::Float32);
        std::vector<float> exported(liveAtZero.size());
        ASSERT_EQ(reader.readFrames(exported.data(), result.framesWritten), result.framesWritten);
        float error = 0;
        for (std::size_t i = 0; i < exported.size(); ++i) {
            error = std::max(error, std::abs(exported[i] - liveAtZero[i]));
        }
        RecordProperty(mode == dsp::UnmaskingMode::StaticCarve ? "static_parity"
                                                               : "sidechain_parity",
                       std::to_string(error));
        EXPECT_LE(error, 2e-6f);
        if (mode == dsp::UnmaskingMode::SidechainDynamic) {
            for (const float intensity : {0.5f, 1.0f, 1.5f, 2.0f}) {
                SCOPED_TRACE(intensity);
                dsp::SignalPath constantLive;
                constantLive.prepare(48000);
                std::vector<float> reference;
                for (const auto *input : {&tone, &silence}) {
                    for (auto &track : tracks) {
                        track.data = input->data();
                    }
                    constantLive.process(tracks, wet.data(), frames, 1, {}, {}, intensity);
                    reference.insert(reference.end(), wet.begin(), wet.end());
                }
                const auto constantExport =
                    dsp::exportMixToWav(clips, destination.string(), dsp::WavFormat::Float32, 1,
                                        frames, {}, {}, {}, {}, intensity);
                ASSERT_TRUE(constantExport.ok) << constantExport.error;
                ASSERT_EQ(constantExport.framesWritten * 2, reference.size());
                dsp::WavReader constantReader;
                ASSERT_TRUE(constantReader.open(destination));
                ASSERT_EQ(constantReader.readFrames(exported.data(), constantExport.framesWritten),
                          constantExport.framesWritten);
                float maxError = 0;
                for (std::size_t i = 0; i < reference.size(); ++i) {
                    ASSERT_TRUE(std::isfinite(reference[i]));
                    ASSERT_TRUE(std::isfinite(exported[i]));
                    maxError = std::max(maxError, std::abs(exported[i] - reference[i]));
                }
                RecordProperty("sidechain_parity_" + std::to_string(intensity), maxError);
                EXPECT_LE(maxError, 2e-6f);
            }
        }
    }
}

// Item 3: below the -50 dBFS silence threshold neither a sine nor noise may produce
// band attenuation, even with a band threshold far below them. Above it, the same
// band does work.
TEST(SignalPathTest, SilenceThresholdBlocksBandReduction) {
    constexpr std::size_t kBlock = 512;
    constexpr std::size_t kBlocks = 120;

    auto run = [&](bool sine, double dbfs) {
        std::vector<float> input(kBlock * 2);
        if (sine) {
            fillContinuousSine(input, 1000.0, dbfs);
        } else {
            fillWhiteNoise(input, dbfs, 11u);
        }
        dsp::SignalPath sp;
        sp.prepare(kTestSr);
        EXPECT_FLOAT_EQ(sp.silenceThresholdDb(), -50.0f);
        dsp::SignalPathTrack track;
        track.data = input.data();
        track.channels = 2;
        track.numFrames = kBlock;
        track.mix.gain = 1.0f;
        track.role = dsp::TrackRole::Vocal;
        track.dynamicEqBandCount = 1;
        track.dynamicEqBands[0].frequencyHz = 1000.0f;
        track.dynamicEqBands[0].q = 2.0f;
        track.dynamicEqBands[0].thresholdDb = -80.0f;
        track.dynamicEqBands[0].ratio = 4.0f;
        track.dynamicEqBands[0].depthDb = -12.0f;
        track.dynamicEqBands[0].isActive = true;
        dsp::MasterLimiterParams limiter{};
        dsp::SmartReverbParams reverb{};
        reverb.enabled = false;
        std::vector<float> out(kBlock * 2);
        float minReduction = 0.0f;
        for (std::size_t b = 0; b < kBlocks; ++b) {
            sp.process(std::span<const dsp::SignalPathTrack>(&track, 1), out.data(), kBlock, 1.0f,
                       limiter, reverb);
            minReduction = std::min(minReduction, sp.lastDynamicBandReductionDb(0));
        }
        return minReduction;
    };

    EXPECT_FLOAT_EQ(run(true, -60.0), 0.0f);
    EXPECT_FLOAT_EQ(run(false, -60.0), 0.0f);
    EXPECT_LT(run(true, -30.0), -1.0f);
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
