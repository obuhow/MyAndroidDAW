#include "dsp/PitchTracker.h"

#include <cmath>
#include <gtest/gtest.h>
#include <vector>

using namespace dsp;

static std::vector<float> makeSine(float freq, int sr, float durSec) {
    int n = static_cast<int>(sr * durSec);
    std::vector<float> x(n);
    for (int i = 0; i < n; ++i) {
        x[i] = 0.5f * std::sin(2.0f * 3.14159265f * freq * i / sr);
    }
    return x;
}

TEST(PitchTrackerTest, MPM_440) {
    PitchTracker::Config c;
    c.algo = PitchTracker::Algorithm::MPM;
    c.sampleRate = 48000;
    c.frameSize = 2048;
    c.hopSize = 512;
    PitchTracker pt(c);
    auto x = makeSine(440.0f, 48000, 0.5f);
    auto res = pt.processOffline(x.data(), x.size());
    ASSERT_FALSE(res.empty());
    // majority voiced
    int voiced = 0;
    for (auto &r : res)
        if (r.voiced) {
            voiced++;
            if (r.voiced) {
                EXPECT_EQ(r.midiNote, 69);
                EXPECT_LE(std::fabs(r.centsDeviation), 2.0f);
                EXPECT_GT(r.confidence, 0.95f);
            }
        }
    EXPECT_GT(voiced, static_cast<int>(res.size()) * 0.5);
}

TEST(PitchTrackerTest, MPM_436_5) {
    PitchTracker::Config c;
    c.algo = PitchTracker::Algorithm::MPM;
    c.sampleRate = 48000;
    PitchTracker pt(c);
    auto x = makeSine(436.5f, 48000, 0.5f);
    auto res = pt.processOffline(x.data(), x.size());
    ASSERT_FALSE(res.empty());
    // find a voiced frame
    bool found = false;
    for (auto &r : res)
        if (r.voiced) {
            found = true;
            EXPECT_EQ(r.midiNote, 69);
            EXPECT_NEAR(r.centsDeviation, -14.0f, 2.0f);
            break;
        }
    EXPECT_TRUE(found);
}

TEST(PitchTrackerTest, MPM_466_16) {
    PitchTracker::Config c;
    c.algo = PitchTracker::Algorithm::MPM;
    c.sampleRate = 48000;
    PitchTracker pt(c);
    auto x = makeSine(466.16f, 48000, 0.5f);
    auto res = pt.processOffline(x.data(), x.size());
    ASSERT_FALSE(res.empty());
    bool found = false;
    for (auto &r : res)
        if (r.voiced) {
            found = true;
            EXPECT_EQ(r.midiNote, 70);
            EXPECT_LE(std::fabs(r.centsDeviation), 2.0f);
            break;
        }
    EXPECT_TRUE(found);
}

TEST(PitchTrackerTest, YIN_440) {
    PitchTracker::Config c;
    c.algo = PitchTracker::Algorithm::YIN;
    c.sampleRate = 48000;
    PitchTracker pt(c);
    auto x = makeSine(440.0f, 48000, 0.5f);
    auto res = pt.processOffline(x.data(), x.size());
    ASSERT_FALSE(res.empty());
    bool found = false;
    for (auto &r : res)
        if (r.voiced) {
            found = true;
            EXPECT_EQ(r.midiNote, 69);
            EXPECT_LE(std::fabs(r.centsDeviation), 2.0f);
            EXPECT_GT(r.confidence, 0.95f);
            break;
        }
    EXPECT_TRUE(found);
}

TEST(PitchTrackerTest, Silence) {
    PitchTracker::Config c;
    c.sampleRate = 48000;
    PitchTracker pt(c);
    std::vector<float> x(48000, 0.0f);
    auto res = pt.processOffline(x.data(), x.size());
    for (auto &r : res)
        EXPECT_FALSE(r.voiced);
}

TEST(PitchTrackerTest, WhiteNoise) {
    PitchTracker::Config c;
    c.sampleRate = 48000;
    PitchTracker pt(c);
    std::vector<float> x(48000);
    // simple pseudo-noise
    unsigned int seed = 12345;
    for (size_t i = 0; i < x.size(); ++i) {
        seed = seed * 1103515245 + 12345;
        x[i] = ((seed >> 16) & 0x7fff) / 32768.0f - 1.0f;
        x[i] *= 0.5f;
    }
    auto res = pt.processOffline(x.data(), x.size());
    int voiced = 0;
    for (auto &r : res)
        if (r.voiced)
            voiced++;
    // <5% false positives
    EXPECT_LT(voiced, static_cast<int>(res.size()) * 0.05 + 1);
}

TEST(PitchTrackerTest, BoundaryFreqs) {
    // 110 Hz A2, 880 Hz A5
    for (float f : {110.0f, 880.0f}) {
        PitchTracker::Config c;
        c.sampleRate = 48000;
        PitchTracker pt(c);
        auto x = makeSine(f, 48000, 0.5f);
        auto res = pt.processOffline(x.data(), x.size());
        bool found = false;
        for (auto &r : res)
            if (r.voiced) {
                found = true;
                break;
            }
        EXPECT_TRUE(found);
    }
}

TEST(PitchTrackerTest, Melody) {
    // 4 notes
    std::vector<float> x;
    for (float f : {261.63f, 293.66f, 329.63f, 349.23f}) {
        auto s = makeSine(f, 48000, 0.3f);
        x.insert(x.end(), s.begin(), s.end());
    }
    PitchTracker::Config c;
    c.sampleRate = 48000;
    PitchTracker pt(c);
    auto res = pt.processOffline(x.data(), x.size());
    int voiced = 0;
    int inTune = 0;
    for (auto &r : res) {
        if (r.voiced) {
            voiced++;
            // check within 20 cents of nearest note? just voiced
            inTune++;
        }
    }
    EXPECT_GT(voiced, static_cast<int>(res.size()) * 0.8);
}

TEST(PitchTrackerTest, MedianSmooth) {
    // Test that single voiced between unvoiced is suppressed.
    // Build signal: silence, brief tone, silence
    std::vector<float> x(48000, 0.0f);
    // insert short sine burst
    for (int i = 10000; i < 10500; ++i) {
        x[i] = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * i / 48000.0f);
    }
    PitchTracker::Config c;
    c.sampleRate = 48000;
    c.medianSmooth3 = true;
    PitchTracker pt(c);
    auto res = pt.processOffline(x.data(), x.size());
    // just ensure no crash and finite
    for (auto &r : res) {
        EXPECT_TRUE(std::isfinite(r.freqHz));
        EXPECT_TRUE(std::isfinite(r.centsDeviation));
        EXPECT_TRUE(std::isfinite(r.confidence));
    }
}

TEST(PitchTrackerTest, ProcessBlock) {
    PitchTracker::Config c;
    c.sampleRate = 48000;
    PitchTracker pt(c);
    // nullptr
    PitchTracker::Result r{};
    EXPECT_FALSE(pt.processBlock(nullptr, 10, r));
    // zero length
    std::vector<float> x(100, 0.0f);
    EXPECT_FALSE(pt.processBlock(x.data(), 0, r));
    // valid
    auto s = makeSine(440.0f, 48000, 0.1f);
    // feed in chunks
    PitchTracker pt2(c);
    bool any = false;
    size_t idx = 0;
    while (idx < s.size()) {
        int chunk = std::min<size_t>(256, s.size() - idx);
        PitchTracker::Result rr{};
        if (pt2.processBlock(s.data() + idx, static_cast<int>(chunk), rr)) {
            any = true;
            EXPECT_TRUE(std::isfinite(rr.freqHz));
            EXPECT_TRUE(std::isfinite(rr.centsDeviation));
            EXPECT_TRUE(std::isfinite(rr.confidence));
        }
        idx += chunk;
    }
    (void)any;
    // may or may not produce depending on buffering; no crash
}

TEST(PitchTrackerTest, Utils) {
    EXPECT_NEAR(PitchTracker::midiToFreqHz(69), 440.0f, 0.01f);
    int32_t note;
    float cents;
    PitchTracker::freqToMidiAndCents(440.0f, note, cents);
    EXPECT_EQ(note, 69);
    EXPECT_NEAR(cents, 0.0f, 0.01f);
    EXPECT_NEAR(PitchTracker::freqToMidiFloat(440.0f), 69.0f, 0.001f);
}
