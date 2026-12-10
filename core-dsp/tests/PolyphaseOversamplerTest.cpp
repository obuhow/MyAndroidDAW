#include "dsp/m5/PolyphaseOversampler.h"
#include "support/BreathGlueReference.h"

#include <gtest/gtest.h>

namespace {
using namespace dsp::m5;
namespace ref = breath_glue_ref;

TEST(PolyphaseOversampler, ImpulseCoefficientsGainAndLatency) {
    PolyphaseOversampler p;
    p.prepare();
    const auto h = ref::halfband();
    std::array<double, 128> impulse{};
    for (std::size_t n = 0; n < impulse.size(); ++n) {
        const auto up = p.upsample(n == 0 ? 1 : 0);
        for (std::size_t phase = 0; phase < up.size(); ++phase) {
            const auto index = 2 * n + phase;
            EXPECT_NEAR(up[phase], index < h.size() ? 2 * h[index] : 0, 2e-15);
        }
        impulse[n] = p.downsample(up);
    }
    const auto peak = std::max_element(impulse.begin(), impulse.end()) - impulse.begin();
    EXPECT_EQ(peak, 47);
    EXPECT_EQ(peak, p.latencySamples());
    EXPECT_NE(peak, 48); // Wrong declared latency.
    const double dc = std::accumulate(impulse.begin(), impulse.end(), 0.0);
    EXPECT_NEAR(dc, 1, 2e-15);
    EXPECT_GT(std::abs(.5 * dc - 1), .49); // Missing interpolation gain.
    for (int n = 0; n <= 94; ++n) {
        EXPECT_NEAR(impulse[n], impulse[94 - n], 2e-16);
    }
    for (double f : {.01, .05, .2, .4}) {
        const auto response = ref::component(std::span<const double>(impulse), f);
        EXPECT_NEAR(std::arg(response * std::polar(1.0, ref::tau * f * peak)), 0, 1e-13);
    }
}

TEST(PolyphaseOversampler, DensePassbandAndStopbandFromPcm) {
    PolyphaseOversampler p;
    p.prepare();
    std::array<double, 96> recovered{};
    for (std::size_t n = 0; n < recovered.size() / 2; ++n) {
        const auto up = p.upsample(n == 0 ? 1 : 0);
        recovered[2 * n] = up[0] * .5;
        recovered[2 * n + 1] = up[1] * .5;
    }
    const auto magnitude = [&](double f) {
        return abs(ref::component(std::span<const double>(recovered), f)) * (recovered.size() / 2);
    };
    double ripple = 0, stop = 0;
    for (int i = 0; i <= 8192; ++i) {
        ripple = std::max(ripple, std::abs(2 * ref::db(magnitude(5.0 / 24 * i / 8192))));
        stop = std::max(stop, magnitude(7.0 / 24 + (5.0 / 24 * i / 8192)));
    }
    RecordProperty("passband_ripple_db", ripple);
    RecordProperty("stopband_db", ref::db(stop));
    EXPECT_LE(ripple, .1);
    EXPECT_LE(ref::db(stop), -90);
    const std::array<double, 1> unfiltered{1};
    EXPECT_GT(ref::db(abs(ref::component(std::span<const double>(unfiltered), .4)) / 2), -90);
}
} // namespace
