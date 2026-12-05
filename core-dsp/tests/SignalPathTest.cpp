#include "dsp/SignalPath.h"

#include <gtest/gtest.h>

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