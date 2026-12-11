#include "dsp/m5/M5SignalPath.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <utility>

#include <gtest/gtest.h>

namespace {

using dsp::m5::M5PathStatus;
using dsp::m5::M5PcmStatus;
using dsp::m5::M5SignalPath;
using dsp::m5::M5SignalPathConfig;

M5PcmStatus readyPcm(void *context, std::int64_t, std::span<float> output) noexcept {
    if (context == nullptr)
        return M5PcmStatus::Invalid;
    std::fill(output.begin(), output.end(), 0.0F);
    return M5PcmStatus::Ready;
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
    config.requireTunedRiff = true;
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
        config.requireTunedRiff = false;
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
    config.requireTunedRiff = true;
    config.tunedRiff = {.context = &owner,
                        .read = readyPcm,
                        .identity = 9,
                        .expectedIdentity = 10,
                        .sampleRate = 48000,
                        .startSample = 0,
                        .endSample = 64};

    auto stale = std::make_unique<M5SignalPath>();
    ASSERT_TRUE(stale->prepare(config));
    EXPECT_EQ(stale->status(), M5PathStatus::Stale);

    config.tunedRiff.expectedIdentity = config.tunedRiff.identity;
    config.tunedRiff.sampleRate = 44100;
    auto invalid = std::make_unique<M5SignalPath>();
    ASSERT_TRUE(invalid->prepare(config));
    EXPECT_EQ(invalid->status(), M5PathStatus::Invalid);

    config.tunedRiff.sampleRate = 48000;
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

} // namespace
