#include "dsp/SignalPath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

namespace {
constexpr double rate = 48000.0;
constexpr std::size_t block = 256;
constexpr std::size_t frames = 12 * block;
using Samples = std::vector<float>;

Samples renderKeysPartition(const Samples &vocal, const Samples &keys, std::span<const float> gains,
                            dsp::UnmaskingMode mode) {
    dsp::SignalPath path;
    path.prepare(rate);
    std::array<dsp::SignalPathTrack, 4> tracks{};
    tracks[0].role = dsp::TrackRole::Vocal;
    tracks[0].mix.gain = 0.2f;
    for (std::size_t i = 0; i < gains.size(); ++i) {
        auto &track = tracks[i + 1];
        track.role = dsp::TrackRole::Keys;
        track.mix.gain = gains[i];
        track.mix.pan = 0.25f;
        track.unmaskMode = mode;
        if (mode == dsp::UnmaskingMode::StaticCarve) {
            track.staticCarveBandCount = 1;
            track.staticCarveBands[0] = {937.5f, -9.0f, 2.0f, true};
        } else {
            track.unmaskBandCount = 1;
            track.unmaskBands[0] = {937.5f, 2.0f, -36.0f, 4.0f, 20.0f, 50.0f, -12.0f, true};
        }
    }

    Samples out(frames * 2);
    const auto active = std::span(tracks).first(gains.size() + 1);
    for (std::size_t offset = 0; offset < frames; offset += block) {
        tracks[0].data = vocal.data() + offset * 2;
        for (auto &track : active.subspan(1)) {
            track.data = keys.data() + offset * 2;
        }
        for (auto &track : active) {
            track.numFrames = block;
        }
        path.process(active, out.data() + offset * 2, block, 1.0f, {}, {});
    }
    return out;
}

TEST(SignalPathBusTest, KeysBusIndependentOfTrackPartition) {
    Samples vocal(frames * 2);
    Samples keys(frames * 2);
    for (std::size_t f = 0; f < frames; ++f) {
        const double phase = 2.0 * std::numbers::pi * static_cast<double>(f) / block;
        vocal[2 * f] = 0.14f + 0.04f * static_cast<float>(std::sin(phase * 2));
        vocal[2 * f + 1] = -0.11f;
        keys[2 * f] = 0.17f * static_cast<float>(std::sin(phase * 5 + 0.3));
        keys[2 * f + 1] = 0.23f * static_cast<float>(std::cos(phase * 5));
    }
    // Powers of two and quarter + quarter + half give the same post-pan PCM
    // before filtering, including the order of float accumulation.
    const std::array one{1.0f};
    const std::array two{0.5f, 0.5f};
    const std::array three{0.25f, 0.25f, 0.5f};
    for (const auto mode :
         {dsp::UnmaskingMode::StaticCarve, dsp::UnmaskingMode::SidechainDynamic}) {
        const char *name =
            mode == dsp::UnmaskingMode::StaticCarve ? "StaticCarve" : "SidechainDynamic";
        const auto expected = renderKeysPartition(vocal, keys, one, mode);
        for (const auto partition : {std::span<const float>(two), std::span<const float>(three)}) {
            SCOPED_TRACE(name);
            SCOPED_TRACE(partition.size());
            const auto actual = renderKeysPartition(vocal, keys, partition, mode);
            float maxAbsError = 0.0f;
            double squaredError = 0.0;
            for (std::size_t i = 0; i < expected.size(); ++i) {
                ASSERT_TRUE(std::isfinite(expected[i]) && std::isfinite(actual[i]));
                const float error = actual[i] - expected[i];
                maxAbsError = std::max(maxAbsError, std::abs(error));
                squaredError += static_cast<double>(error) * error;
            }
            std::cout << name << " 1 vs " << partition.size()
                      << " Keys: maxAbsError PCM=" << maxAbsError
                      << ", RMS error=" << std::sqrt(squaredError / expected.size()) << '\n';
            EXPECT_LE(maxAbsError, 2e-6f);
        }
    }
}
} // namespace
