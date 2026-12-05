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

TEST(SignalPathTest, RoleDefaultOther) {
    EXPECT_EQ(static_cast<int>(dsp::TrackRole::Other), 6);
}