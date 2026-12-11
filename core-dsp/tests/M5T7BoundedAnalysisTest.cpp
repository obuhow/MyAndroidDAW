#include "dsp/m5/HarmonicContextAnalyzer.h"
#include "dsp/m5/M5ControlProvider.h"
#include "dsp/m5/M5FeatureExtractor.h"

#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <vector>

namespace {
using namespace dsp::m5;

struct ModSink {
    std::vector<ModulationFrame> frames;
    static bool put(void *context, const ModulationFrame &frame) noexcept {
        static_cast<ModSink *>(context)->frames.push_back(frame);
        return true;
    }
};

struct HarmonicSink {
    std::vector<HarmonicContextFrame> frames;
    static bool put(void *context, const HarmonicContextFrame &frame) noexcept {
        static_cast<HarmonicSink *>(context)->frames.push_back(frame);
        return true;
    }
};

std::vector<float> signal(std::size_t count, float frequency) {
    std::vector<float> result(count);
    for (std::size_t i = 0; i < count; ++i)
        result[i] = 0.2f * std::sin(2.0 * 3.141592653589793 * frequency * i / 48000.0);
    return result;
}

TEST(M5T7BoundedAnalysis, ModulationPartitionsMatchWholeBuffer) {
    const auto pcm = signal(2048 + 11 * 512, 220.0f);
    M5FeatureExtractor extractor;
    const auto reference = extractor.extract(17, pcm);
    ASSERT_TRUE(reference.valid());

    M5FeatureExtractor::IncrementalSession session(extractor);
    ASSERT_TRUE(session.prepare(17, 0, static_cast<std::int64_t>(pcm.size())));
    ModSink sink;
    std::size_t position = 0;
    const std::array<std::size_t, 9> partitions{1, 64, 511, 512, 1024, 4096, 17, 73, 29};
    std::size_t cursor = 0;
    while (position < pcm.size()) {
        const auto count =
            std::min(partitions[cursor++ % partitions.size()], pcm.size() - position);
        ASSERT_TRUE(session.consume(static_cast<std::int64_t>(position),
                                    std::span<const float>(pcm).subspan(position, count),
                                    std::span<const float>(pcm).subspan(position, count), &sink,
                                    ModSink::put));
        position += count;
    }
    ASSERT_TRUE(session.finish(&sink, ModSink::put));
    ASSERT_EQ(sink.frames.size(), reference.frameCount());
    for (std::size_t i = 0; i < sink.frames.size(); ++i) {
        EXPECT_EQ(sink.frames[i].frameIndex, reference.frame(i).frameIndex);
        EXPECT_EQ(sink.frames[i].validFlags, reference.frame(i).validFlags);
        EXPECT_EQ(sink.frames[i].midiNote, reference.frame(i).midiNote);
        EXPECT_NEAR(sink.frames[i].freqHz, reference.frame(i).freqHz, 1e-5f);
        EXPECT_NEAR(sink.frames[i].spectralCentroidHz, reference.frame(i).spectralCentroidHz,
                    1e-5f);
    }
}

TEST(M5T7BoundedAnalysis, HarmonicPartitionsRetainFrameCoordinates) {
    const auto pcm = signal(8192 + 7 * 512, 261.625565f);
    HarmonicContextAnalyzer::Config config{.sourceStart = 0, .revision = 19};
    const auto reference = HarmonicContextAnalyzer::analyze(config, pcm);
    ASSERT_TRUE(reference.has_value());

    HarmonicContextAnalyzer::IncrementalSession session(config);
    ASSERT_TRUE(session.prepare(static_cast<std::int64_t>(pcm.size())));
    HarmonicSink sink;
    for (std::size_t position = 0; position < pcm.size();) {
        const auto count = std::min<std::size_t>(137, pcm.size() - position);
        ASSERT_TRUE(session.consume(static_cast<std::int64_t>(position),
                                    std::span<const float>(pcm).subspan(position, count), {}, &sink,
                                    HarmonicSink::put));
        position += count;
    }
    ASSERT_TRUE(session.finish(&sink, HarmonicSink::put));
    ASSERT_EQ(sink.frames.size(), reference->frameCount());
    for (std::size_t i = 0; i < sink.frames.size(); ++i) {
        EXPECT_EQ(sink.frames[i].frameIndex,
                  reference
                      ->read(reference->config().sourceStart + HarmonicContextTimeline::kWindow +
                                 static_cast<std::int64_t>(i) * HarmonicContextTimeline::kHop,
                             config.revision)
                      .frameIndex);
        EXPECT_EQ(sink.frames[i].validFlags,
                  reference->read(sink.frames[i].frameIndex, config.revision).validFlags);
    }
}

TEST(M5T7BoundedAnalysis, PageProviderReadsSerializedFrames) {
    const auto pcm = signal(2048 + 3 * 512, 220.0f);
    M5FeatureExtractor extractor;
    const auto timeline = extractor.extract(23, pcm);
    ASSERT_TRUE(timeline.valid());
    const auto path = std::filesystem::temp_directory_path() / "m5-t7-provider-test.bin";
    std::string error;
    auto store = M5TimelineStore::create(
        path, {23, 48000, 2048, 512, static_cast<std::int64_t>(pcm.size()), 1, 2}, &error);
    ASSERT_TRUE(store.valid()) << error;
    for (std::size_t i = 0; i < timeline.frameCount(); ++i)
        ASSERT_TRUE(store.append(timeline.frame(i), &error)) << error;
    ASSERT_TRUE(store.finalize(&error)) << error;
    auto opened = M5TimelineStore::open(path, &error);
    ASSERT_TRUE(opened.valid()) << error;
    PagedModulationProvider provider(opened);
    ASSERT_EQ(provider.frameCount(), timeline.frameCount());
    for (std::size_t i = 0; i < timeline.frameCount(); ++i) {
        ModulationFrame frame{};
        ASSERT_EQ(provider.readFrameByIndex(i, frame), M5ControlStatus::Valid);
        EXPECT_EQ(frame.frameIndex, timeline.frame(i).frameIndex);
        EXPECT_EQ(frame.validFlags, timeline.frame(i).validFlags);
    }
    std::filesystem::remove(path);
}

TEST(M5T7BoundedAnalysis, ProviderStatusesPreserveNeutralMissingAndStale) {
    ModulationTimeline empty;
    InMemoryModulationProvider missing(&empty);
    ModulationFrame modulation{};
    EXPECT_EQ(missing.identity(), 0u);
    EXPECT_EQ(missing.frameCount(), 0u);
    EXPECT_EQ(missing.lookupAtSample(0, modulation), M5ControlStatus::Missing);

    const auto pcm = signal(2048 + 512, 220.0f);
    M5FeatureExtractor extractor;
    const auto timeline = extractor.extract(31, pcm);
    ASSERT_TRUE(timeline.valid());
    InMemoryModulationProvider provider(timeline);
    EXPECT_EQ(provider.lookupAtSample(0, modulation), M5ControlStatus::Neutral);
    EXPECT_EQ(provider.lookupAtSample(timeline.windowSize(), modulation), M5ControlStatus::Valid);
    ASSERT_EQ(provider.readFrameByIndex(provider.frameCount(), modulation),
              M5ControlStatus::Neutral);
}

TEST(M5T7BoundedAnalysis, IncrementalHarmonicBassMatchesWholeBuffer) {
    const auto keys = signal(8192 + 8 * 512, 261.625565f);
    const auto bass = signal(keys.size(), 55.0f);
    HarmonicContextAnalyzer::Config config{.sourceStart = 0, .revision = 37};
    const auto reference = HarmonicContextAnalyzer::analyze(config, keys, bass);
    ASSERT_TRUE(reference.has_value());

    HarmonicContextAnalyzer::IncrementalSession session(config);
    ASSERT_TRUE(session.prepare(static_cast<std::int64_t>(keys.size())));
    HarmonicSink sink;
    for (std::size_t position = 0; position < keys.size();) {
        const auto count = std::min<std::size_t>(193, keys.size() - position);
        ASSERT_TRUE(session.consume(static_cast<std::int64_t>(position),
                                    std::span<const float>(keys).subspan(position, count),
                                    std::span<const float>(bass).subspan(position, count), &sink,
                                    HarmonicSink::put));
        position += count;
    }
    ASSERT_TRUE(session.finish(&sink, HarmonicSink::put));
    ASSERT_EQ(sink.frames.size(), reference->frameCount());
    for (std::size_t i = 0; i < sink.frames.size(); ++i) {
        const auto expected = reference->read(sink.frames[i].frameIndex, config.revision);
        EXPECT_EQ(sink.frames[i].frameIndex, expected.frameIndex);
        EXPECT_EQ(sink.frames[i].validFlags, expected.validFlags);
        EXPECT_EQ(sink.frames[i].bassMidiNote, expected.bassMidiNote);
    }
}

} // namespace
