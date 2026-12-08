#include "TemporaryPath.h"
#include "dsp/OfflineMixdown.h"
#include "dsp/StyleSnapshot.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <numbers>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {
constexpr std::size_t rate = 48000;
constexpr std::size_t block = 256;
using Samples = std::vector<float>;

Samples tone(float amplitude, float frequency = 1000.0f) {
    Samples result(rate);
    for (std::size_t i = 0; i < rate; ++i)
        result[i] = amplitude * std::sin(2.0f * std::numbers::pi_v<float> * frequency *
                                         static_cast<float>(i) / static_cast<float>(rate));
    return result;
}

Samples noise() {
    Samples result(rate);
    std::uint32_t state = 42;
    for (auto &sample : result) {
        state = state * 1664525U + 1013904223U;
        sample = (static_cast<float>(state >> 8) / 16777216.0f - 0.5f) * 0.5f;
    }
    return result;
}

double rms(const Samples &samples, std::size_t begin, std::size_t end, std::size_t channel = 0) {
    double energy = 0;
    for (std::size_t f = begin; f < end; ++f) {
        const double value = f * 2 + channel < samples.size() ? samples[f * 2 + channel] : 0;
        energy += value * value;
    }
    return std::sqrt(energy / static_cast<double>(end - begin));
}

double db(double value) { return 20.0 * std::log10(value); }

// WavReader clamps decoded floats. Read the IEEE float payload of the 44-byte
// header written by WavWriter so this regression can see samples above full scale.
void readRawStereoFloatWav(const std::filesystem::path &path, Samples &samples) {
    dsp::WavReader reader;
    ASSERT_TRUE(reader.open(path));
    ASSERT_EQ(reader.format(), dsp::WavFormat::Float32);
    ASSERT_EQ(reader.sampleRate(), rate);
    ASSERT_EQ(reader.channels(), 2);

    std::ifstream stream(path, std::ios::binary);
    std::array<char, 44> header{};
    ASSERT_TRUE(stream.read(header.data(), header.size()));
    ASSERT_EQ(std::string_view(header.data() + 36, 4), "data");
    samples.resize(reader.totalFrames() * 2);
    std::vector<std::uint8_t> bytes(samples.size() * 4);
    ASSERT_TRUE(stream.read(reinterpret_cast<char *>(bytes.data()), bytes.size()));
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const auto *sample = bytes.data() + i * 4;
        const auto bits = static_cast<std::uint32_t>(sample[0]) |
                          (static_cast<std::uint32_t>(sample[1]) << 8) |
                          (static_cast<std::uint32_t>(sample[2]) << 16) |
                          (static_cast<std::uint32_t>(sample[3]) << 24);
        samples[i] = std::bit_cast<float>(bits);
    }
}

void expectFiniteAndWithinFullScale(std::span<const float> samples, std::string_view stage) {
    SCOPED_TRACE(stage);
    ASSERT_TRUE(std::ranges::all_of(samples, [](float sample) { return std::isfinite(sample); }));
    EXPECT_EQ(std::ranges::count_if(samples, [](float sample) { return std::abs(sample) > 1.0f; }),
              0);
}

class LiveExportParityTest : public testing::Test {
  protected:
    dsp::test::UniqueTempDirectory directory{"live_export_parity"};
    std::vector<dsp::MixdownTrackSpec> specs;
    std::vector<Samples> inputs;

    void add(Samples samples, dsp::TrackRole role = dsp::TrackRole::Other) {
        dsp::MixdownTrackSpec spec;
        spec.wavPath = (directory.path() / (std::to_string(specs.size()) + ".wav")).string();
        spec.role = role;
        dsp::WavWriter writer;
        ASSERT_TRUE(writer.open(spec.wavPath, rate, 1, dsp::WavFormat::Float32));
        ASSERT_TRUE(writer.writeFrames(samples.data(), samples.size()));
        ASSERT_TRUE(writer.close());
        specs.push_back(spec);
        inputs.push_back(std::move(samples));
    }

    Samples offline(const dsp::SmartReverbParams &reverb = {}, bool bypass = false,
                    const dsp::ReverbParams &legacy = {}, std::size_t blockSize = block,
                    float intensity = 1.0f) {
        const auto path = directory.path() / "out.wav";
        const auto result =
            dsp::exportMixToWav(specs, path.string(), dsp::WavFormat::Float32, 1.0f, blockSize, {},
                                legacy, {}, reverb, intensity, bypass);
        EXPECT_TRUE(result.ok) << result.error;
        Samples samples;
        readRawStereoFloatWav(path, samples);
        return samples;
    }

    Samples live(std::size_t frames, const dsp::SmartReverbParams &reverb = {}, bool bypass = false,
                 bool compact = false, std::size_t blockSize = block, float intensity = 1.0f) {
        dsp::SignalPath path;
        path.prepare(rate);
        Samples out(frames * 2);
        std::vector<Samples> buffers(specs.size(), Samples(blockSize));
        std::vector<dsp::SignalPathTrack> tracks(specs.size());
        for (std::size_t offset = 0; offset < frames; offset += blockSize) {
            const auto count = std::min(blockSize, frames - offset);
            std::size_t activeTracks = 0;
            for (std::size_t i = 0; i < specs.size(); ++i) {
                const auto &s = specs[i];
                if (compact &&
                    (offset + count <= s.startFrame || offset >= s.startFrame + inputs[i].size())) {
                    continue;
                }
                auto &t = tracks[activeTracks++];
                t.trackIndex = i;
                std::fill(buffers[i].begin(), buffers[i].end(), 0);
                for (std::size_t f = 0; f < count; ++f)
                    if (offset + f >= s.startFrame && offset + f - s.startFrame < inputs[i].size())
                        buffers[i][f] = inputs[i][offset + f - s.startFrame];
                t.data = buffers[i].data();
                t.channels = 1;
                t.numFrames = count;
                t.role = s.role;
                t.mix = s.params;
                t.eq = s.eq;
                t.eqActive = s.eq.enabled;
                t.reverbSend = s.reverbSend;
                t.dynamicEqBandCount = s.dynamicEqBandCount;
                std::copy_n(s.dynamicEqBands, s.dynamicEqBandCount, t.dynamicEqBands);
                t.unmaskMode = s.unmaskMode;
                t.unmaskBandCount = s.unmaskBandCount;
                std::copy_n(s.unmaskBands, s.unmaskBandCount, t.unmaskBands);
                t.staticCarveBandCount = s.staticCarveBandCount;
                std::copy_n(s.staticCarveBands, s.staticCarveBandCount, t.staticCarveBands);
            }
            path.process(std::span(tracks).first(activeTracks), out.data() + offset * 2, count,
                         1.0f, {}, reverb, intensity, bypass);
        }
        return out;
    }

    void near(std::span<const float> a, std::span<const float> b, std::string_view label = {}) {
        ASSERT_EQ(a.size(), b.size());
        float error = 0;
        for (std::size_t i = 0; i < a.size(); ++i) {
            ASSERT_TRUE(std::isfinite(a[i]) && std::isfinite(b[i])) << "sample " << i;
            error = std::max(error, std::abs(a[i] - b[i]));
        }
        if (!label.empty())
            std::cout << label << " maxAbsError PCM=" << error << '\n';
        EXPECT_LE(error, 2e-6f);
    }
};

TEST_F(LiveExportParityTest, ConstantChannelEqWithStyleControlsMuteAndSolo) {
    add(tone(0.1f), dsp::TrackRole::Vocal);
    add(tone(0.1f, 251.0f), dsp::TrackRole::Other);
    specs[0].eq = {true, true, 180.0f, -2.0f, -9.0f, 1000.0f, 3.0f};
    specs[0].dynamicEqBandCount = 1;
    specs[0].dynamicEqBands[0] = {1000.0f, 1.0f, -35.0f, 3.0f, 5.0f, 100.0f, -6.0f, true};
    const auto check = [&](float intensity, bool bypass, std::string_view label) {
        auto withEq = live(rate, {}, bypass, false, 191, intensity);
        near(withEq, offline({}, bypass, {}, 191, intensity), label);
        specs[0].eq.enabled = false;
        const auto flat = live(rate, {}, bypass, false, 191, intensity);
        specs[0].eq.enabled = true;
        EXPECT_LT(rms(withEq, rate / 2, rate), rms(flat, rate / 2, rate));
        return withEq;
    };
    specs[0].dynamicEqBandCount = 0;
    const auto noStyle = check(1.0f, false, "ChannelEq without style");
    specs[0].dynamicEqBandCount = 1;
    check(1.0f, false, "ChannelEq with active style");
    near(noStyle, check(1.0f, true, "ChannelEq with A/B bypass"));
    near(noStyle, check(0.0f, false, "ChannelEq at 0% style"));
    specs[1].params.muted = true;
    const auto mutedOther = check(1.0f, false, "ChannelEq with other track muted");
    specs[1].params.muted = false;
    specs[0].params.solo = true;
    near(mutedOther, check(1.0f, false, "ChannelEq on solo track"));
}

TEST_F(LiveExportParityTest, ExportRejectsUnsupportedBlockSize) {
    constexpr std::size_t frames = 4800;
    add(Samples(frames, 0.25f));
    const auto existing = directory.path() / "existing.wav";
    std::filesystem::copy_file(specs.front().wavPath, existing);
    const auto readBytes = [](const std::filesystem::path &path) {
        std::ifstream stream(path, std::ios::binary);
        EXPECT_TRUE(stream.is_open());
        return std::string(std::istreambuf_iterator<char>(stream), {});
    };
    const auto original = readBytes(existing);
    ASSERT_FALSE(original.empty());

    for (const std::size_t blockSize : {4800, 4097}) {
        SCOPED_TRACE(blockSize);
        const auto output = directory.path() / (std::to_string(blockSize) + ".wav");
        const auto exportTo = [&](const std::filesystem::path &path) {
            return dsp::exportMixToWav(specs, path.string(), dsp::WavFormat::Float32, 1.0f,
                                       blockSize);
        };
        const auto result = exportTo(output);
        EXPECT_FALSE(result.ok);
        EXPECT_FALSE(result.error.empty());
        EXPECT_FALSE(std::filesystem::exists(output));

        const auto overwrite = exportTo(existing);
        EXPECT_FALSE(overwrite.ok);
        EXPECT_FALSE(overwrite.error.empty());
        EXPECT_TRUE(readBytes(existing) == original);
    }
}

TEST_F(LiveExportParityTest, ExportProcessesAllFramesAtMaximumBlockSize) {
    constexpr auto blockSize = dsp::SignalPath::kMaxFrames;
    constexpr std::size_t frames = 4800;
    add(Samples(frames, 0.25f));
    const auto expected = live(frames, {}, false, false, blockSize);
    const auto actual = offline({}, false, {}, blockSize);

    ASSERT_EQ(actual.size(), 2 * frames);
    ASSERT_GT(rms(expected, blockSize, frames), 0.0);
    std::cout << "Float32 WAV frames=" << actual.size() / 2
              << ", final block frames=" << frames - blockSize << '\n';
    near(expected, actual, "SignalPath vs Float32 export at maximum block size");
}

TEST_F(LiveExportParityTest, VocalStateSurvivesLiveListCompaction) {
    auto shortVocal = tone(0.45f, 1000.0f);
    shortVocal.resize(32 * block);
    add(std::move(shortVocal), dsp::TrackRole::Vocal);
    add(tone(0.10f, 700.0f), dsp::TrackRole::Vocal);
    for (auto &spec : specs) {
        spec.dynamicEqBandCount = 1;
        spec.dynamicEqBands[0] = {1000.0f, 1.2f, -32.0f, 4.0f, 35.0f, 150.0f, -15.0f, true};
    }
    specs[1].eq.enabled = true;
    specs[1].eq.midGainDb = 5.0f;
    const auto exported = offline();
    near(live(rate, {}, false, true), exported, "Live compaction vs export");
}

TEST_F(LiveExportParityTest, Bounded397HzToneDoesNotOverloadOrdinaryReverb) {
    constexpr float send = 0.5f;
    constexpr std::size_t exportBlock = 1024;
    constexpr std::size_t fade = rate / 100;
    const dsp::ReverbParams reverb{true, 0.55f, 0.45f, 1.0f, 0.5f};
    dsp::StyleSnapshotData noStyle;
    noStyle.masterReverb = reverb;
    const auto params = dsp::reverbParamsFromSnapshot(noStyle);

    Samples input(rate * 2);
    for (std::size_t frame = 0; frame < rate; ++frame) {
        const auto ramp = std::min({frame, rate - 1 - frame, fade});
        const auto envelope = static_cast<double>(ramp) / fade;
        const auto phase = 2.0 * std::numbers::pi * 397.0 * static_cast<double>(frame) / rate;
        const auto sample = static_cast<float>(0.35f * envelope * std::sin(phase));
        input[frame * 2] = input[frame * 2 + 1] = sample;
    }

    dsp::MixdownTrackSpec spec;
    spec.wavPath = (directory.path() / "tone.wav").string();
    spec.reverbSend = send;
    dsp::WavWriter writer;
    ASSERT_TRUE(writer.open(spec.wavPath, rate, 2, dsp::WavFormat::Float32));
    ASSERT_TRUE(writer.writeFrames(input.data(), rate));
    ASSERT_TRUE(writer.close());

    const auto outPath = directory.path() / "tone-export.wav";
    const auto result = dsp::exportMixToWav({&spec, 1}, outPath.string(), dsp::WavFormat::Float32,
                                            1.0f, exportBlock, {}, reverb, {}, params);
    ASSERT_TRUE(result.ok) << result.error;
    ASSERT_GT(result.framesWritten, rate);
    Samples exported;
    ASSERT_NO_FATAL_FAILURE(readRawStereoFloatWav(outPath, exported));
    ASSERT_EQ(exported.size(), result.framesWritten * 2);
    expectFiniteAndWithinFullScale(exported, "raw Float32 export");
    input.resize(exported.size());

    dsp::SignalPath path;
    path.prepare(rate);
    auto render = [&](std::size_t blockFrames, const dsp::SmartReverbParams &settings) {
        path.reset();
        dsp::SignalPathTrack track;
        track.trackIndex = 0;
        track.channels = 2;
        track.reverbSend = send;
        Samples output(input.size());
        for (std::size_t offset = 0; offset < result.framesWritten; offset += blockFrames) {
            track.numFrames = std::min(blockFrames, result.framesWritten - offset);
            track.data = input.data() + offset * 2;
            path.process({&track, 1}, output.data() + offset * 2, track.numFrames, 1.0f, {},
                         settings);
        }
        return output;
    };

    const auto dry = render(block, {});
    // A single track at unity master gain feeds its post-fader contribution to the send.
    Samples wet = dry;
    for (auto &sample : wet)
        sample *= send;
    dsp::StereoReverb ordinary;
    ordinary.prepare(rate);
    ordinary.setParams(reverb);
    ordinary.processWetStereoInPlace(wet.data(), result.framesWritten);
    expectFiniteAndWithinFullScale(wet, "isolated wet");
    EXPECT_GT(rms(wet, 0, rate), 1e-4);
    EXPECT_GT(rms(wet, rate, result.framesWritten), 1e-5);

    Samples mixed = dry;
    for (std::size_t i = 0; i < mixed.size(); ++i)
        mixed[i] += wet[i];

    for (const std::size_t blockFrames : {191u, 256u, 1024u}) {
        SCOPED_TRACE(blockFrames);
        const auto liveOutput = render(blockFrames, params);
        expectFiniteAndWithinFullScale(liveOutput, "live");
        near(liveOutput, mixed);
        near(liveOutput, exported);
    }
}

TEST_F(LiveExportParityTest, SmartReverbDiffuserFeedbackDoesNotOverload) {
    // T5-R1d: one second of seed-42 noise, then silence while the reverb drains.
    add(noise());
    specs[0].reverbSend = 0.5f;
    dsp::SmartReverbParams reverb;
    reverb.enabled = true;
    reverb.reverb = {true, 1.0f, 0.45f, 1.0f, 0.5f};
    reverb.wetEqEnabled = false;
    reverb.preDelayMs = 0.0f;
    reverb.duckingEnabled = false;

    const auto rendered = live(rate * 2, reverb);
    const auto dry = live(rate * 2);
    Samples wet(rendered.size());
    for (std::size_t i = 0; i < wet.size(); ++i)
        wet[i] = rendered[i] - dry[i];
    expectFiniteAndWithinFullScale(wet, "SmartReverb wet");
    expectFiniteAndWithinFullScale(rendered, "SignalPath master");
}

dsp::StyleSnapshotData vintageWarmthReverb() {
    // SmartReverb settings from the factory Vintage Warmth preset.
    dsp::StyleSnapshotData snapshot;
    snapshot.smartReverbEnabled = true;
    snapshot.wetHpfFreqHz = 400.0f;
    snapshot.wetLpfFreqHz = 8000.0f;
    snapshot.preDelayMs = 20.0f;
    snapshot.duckThresholdDb = -20.0f;
    snapshot.duckRatio = 1.0f;
    snapshot.duckAttackMs = 5.0f;
    snapshot.duckReleaseMs = 150.0f;
    snapshot.decayTime = 2.0f;
    snapshot.damping = 0.4f;
    snapshot.wetGainDb = -12.0f;
    snapshot.masterReverb = {true, 0.55f, 0.45f, 0.8f, 0.5f};
    return snapshot;
}

class ReverbTailTest : public LiveExportParityTest, public testing::WithParamInterface<bool> {
  protected:
    static constexpr std::size_t gapEnd = 4 * rate;

    dsp::SmartReverbParams settings() const {
        auto snapshot = vintageWarmthReverb();
        snapshot.smartReverbEnabled = GetParam();
        return dsp::reverbParamsFromSnapshot(snapshot);
    }

    Samples render(const Samples &timeline, bool zeroSend, bool omitGap) const {
        auto path = std::make_unique<dsp::SignalPath>();
        path->prepare(rate);
        const auto reverb = settings();
        Samples output(2 * timeline.size());
        for (std::size_t offset = 0; offset < timeline.size();) {
            auto count = std::min(block, timeline.size() - offset);
            if (!omitGap && offset < rate)
                count = std::min(count, rate - offset);
            dsp::SignalPathTrack track;
            track.data = timeline.data() + offset;
            track.channels = 1;
            track.numFrames = count;
            track.reverbSend = zeroSend && offset >= rate ? 0.0f : 1.0f;
            auto tracks = std::span<const dsp::SignalPathTrack>(&track, 1);
            if (omitGap && offset >= rate && offset < gapEnd)
                tracks = {};
            path->process(tracks, output.data() + 2 * offset, count, 1.0f, {}, reverb);
            offset += count;
        }
        return output;
    }

    void expectDecay(const Samples &output, std::string_view label) {
        const double early = rms(output, rate, rate + rate / 4);
        const double late = rms(output, gapEnd - rate / 4, gapEnd);
        std::cout << label << " RMS early=" << early << " late=" << late << '\n';
        EXPECT_GT(early, 1e-5);
        EXPECT_LT(late, early * 0.01);
    }
};

TEST_P(ReverbTailTest, ReverbTailContinuesWithZeroSends) {
    auto timeline = noise();
    timeline.resize(gapEnd);
    const auto tail = render(timeline, true, false);
    const auto reference = render(timeline, false, false);
    expectDecay(tail, "Zero send");
    expectDecay(reference, "Silent PCM at 100% send");
    near(std::span(tail).subspan(2 * rate), std::span(reference).subspan(2 * rate),
         "Zero send vs silent PCM");
}

TEST_P(ReverbTailTest, ReverbTailDoesNotFreezeBetweenClips) {
    auto first = noise();
    auto second = tone(0.01f);
    add(first);
    add(second);
    specs[0].reverbSend = 1.0f;
    specs[1].reverbSend = 1.0f;
    specs[1].startFrame = gapEnd;

    first.resize(gapEnd);
    first.insert(first.end(), second.begin(), second.end());
    const auto rendered = render(first, false, true);
    const auto exported = offline(settings());
    ASSERT_GE(exported.size(), rendered.size());
    expectDecay(rendered, "No active clips");
    expectDecay(exported, "Float32 export");
    near(rendered, std::span(exported).first(rendered.size()), "SignalPath vs Float32 export");

    // Compare the attack of the second clip against a pass with no previous energy.
    std::fill_n(first.begin(), rate, 0.0f);
    const auto isolated = render(first, false, true);
    near(std::span(rendered).subspan(2 * gapEnd, 2 * block),
         std::span(isolated).subspan(2 * gapEnd, 2 * block), "Second clip vs isolated attack");
}

INSTANTIATE_TEST_SUITE_P(ReverbModes, ReverbTailTest, testing::Bool(),
                         [](const testing::TestParamInfo<bool> &mode) {
                             return mode.param ? "SmartReverb" : "StereoReverb";
                         });

TEST_F(LiveExportParityTest, StyleBypassRestoresMasterReverb) {
    add(noise());
    specs[0].reverbSend = 0.5f;
    auto snapshot = vintageWarmthReverb();
    const auto vintage = dsp::reverbParamsFromSnapshot(snapshot);
    snapshot.smartReverbEnabled = false;
    const auto ordinary = dsp::reverbParamsFromSnapshot(snapshot);
    snapshot.smartReverbEnabled = true;
    snapshot.masterReverb.enabled = false;
    const auto disabled = dsp::reverbParamsFromSnapshot(snapshot);

    const std::array settings{ordinary, vintage, vintage, disabled};
    std::array<Samples, 4> rendered;
    std::array<Samples, 4> exported;
    for (std::size_t i = 0; i < settings.size(); ++i) {
        const bool bypass = i >= 2;
        rendered[i] = live(2 * rate, settings[i], bypass);
        exported[i] = offline(settings[i], bypass);
        std::cout << "ABCD"[i] << " tail RMS live=" << rms(rendered[i], rate, rate + rate / 4)
                  << " export=" << rms(exported[i], rate, rate + rate / 4)
                  << " exportFrames=" << exported[i].size() / 2 << '\n';
        near(live(exported[i].size() / 2, settings[i], bypass), exported[i],
             std::string("Live/Export ") + "ABCD"[i]);
        expectFiniteAndWithinFullScale(exported[i], "raw Float32 export");
    }
    near(rendered[0], rendered[2], "Live A/C");
    near(exported[0], exported[2], "Export A/C");
    for (const auto *passes : {&rendered, &exported}) {
        EXPECT_GT(rms((*passes)[0], rate, rate + rate / 4), 1e-5);
        EXPECT_GT(rms((*passes)[1], rate, rate + rate / 4), 1e-5);
        EXPECT_EQ(rms((*passes)[3], rate, rate + rate / 4), 0.0);
    }
    near(rendered[3], live(2 * rate));
    near(exported[3], offline());
}

TEST_F(LiveExportParityTest, StyleBypassPreservesReverbSettings) {
    constexpr std::size_t segment = 128 * block;
    auto input = noise();
    input.resize(segment);
    auto smartInput = input;
    smartInput.insert(smartInput.end(), input.begin(), input.end());
    add(std::move(smartInput));
    specs[0].reverbSend = 0.5f;

    const auto snapshot = vintageWarmthReverb();
    const auto vintage = dsp::reverbParamsFromSnapshot(snapshot);
    dsp::SmartReverbParams ordinary;
    ordinary.reverb = snapshot.masterReverb;
    const auto stereoReference = live(segment, ordinary);
    const auto smartReference = live(2 * segment, vintage);

    // The inactive algorithm retains its DSP state. Compare each selected return
    // with an independent path that only ever ran that algorithm.
    dsp::SignalPath path;
    path.prepare(rate);
    dsp::SignalPathTrack track;
    track.channels = 1;
    track.numFrames = block;
    track.reverbSend = 0.5f;
    Samples output(2 * segment);
    for (std::size_t phase = 0; phase < 3; ++phase) {
        const bool bypass = phase == 1;
        for (std::size_t offset = 0; offset < segment; offset += block) {
            track.data = input.data() + offset;
            path.process(std::span(&track, 1), output.data() + 2 * offset, block, 1.0f, {}, vintage,
                         1.0f, bypass);
        }
        expectFiniteAndWithinFullScale(output, "Smart → Stereo → Smart");
        if (phase == 0) {
            near(output, std::span(smartReference).first(2 * segment));
        } else if (bypass) {
            near(output, stereoReference);
        } else {
            // The style gain ramps back up. Compare the resumed wet waveform after
            // it settles; this is a routing/state check, not a click measurement.
            constexpr std::size_t settle = 2 * 48 * block;
            near(std::span(output).subspan(settle),
                 std::span(smartReference).subspan(2 * segment + settle));
        }
    }
}

TEST_F(LiveExportParityTest, SmartReverbPreservesWetAndTail) {
    add(tone(0.2f, 100), dsp::TrackRole::Vocal);
    specs[0].reverbSend = 1.0f;
    dsp::StyleSnapshotData snapshot;
    snapshot.smartReverbEnabled = true;
    snapshot.decayTime = 3.5f;
    snapshot.damping = 0.25f;
    snapshot.preDelayMs = 35.0f;
    snapshot.wetHpfFreqHz = 400.0f;
    snapshot.wetLpfFreqHz = 7000.0f;
    snapshot.wetGainDb = -12.0f;
    snapshot.duckThresholdDb = -22.0f;
    snapshot.duckRatio = 2.0f;
    snapshot.duckAttackMs = 5.0f;
    snapshot.duckReleaseMs = 200.0f;
    const auto reverb = dsp::reverbParamsFromSnapshot(snapshot);
    const auto outPath = directory.path() / "smart-export.wav";
    const auto result = dsp::exportMixToWav(specs, outPath.string(), dsp::WavFormat::Float32, 1.0f,
                                            1024, {}, {}, {}, reverb);
    ASSERT_TRUE(result.ok) << result.error;
    Samples exported;
    ASSERT_NO_FATAL_FAILURE(readRawStereoFloatWav(outPath, exported));
    ASSERT_EQ(exported.size(), result.framesWritten * 2);
    ASSERT_GE(result.framesWritten, rate + rate / 4);

    const auto rendered = live(result.framesWritten, reverb);
    near(rendered, exported, "SmartReverb unity Live/Float32 Export");
    expectFiniteAndWithinFullScale(exported, "raw Float32 export");
    const auto dry = live(result.framesWritten);
    auto withoutDucking = reverb;
    withoutDucking.duckingEnabled = false;
    const auto unducked = live(result.framesWritten, withoutDucking);
    auto withoutEq = withoutDucking;
    withoutEq.wetEqEnabled = false;
    const auto unfiltered = live(result.framesWritten, withoutEq);
    const auto wetRms = [&dry](Samples mix) {
        for (std::size_t i = 0; i < mix.size(); ++i)
            mix[i] -= dry[i];
        return rms(mix, rate / 2, rate);
    };
    const double wet = wetRms(rendered);
    RecordProperty("steady_unity_wet_rms", std::to_string(wet));
    EXPECT_GT(wet, 1e-5);
    EXPECT_LT(wet, 0.9 * wetRms(unducked));
    EXPECT_LT(wetRms(unducked), 0.25 * wetRms(unfiltered));
    EXPECT_GT(rms(rendered, rate, rate + rate / 4), 1e-5);

    constexpr float intensity = 0.5f;
    const auto half = dsp::exportMixToWav(specs, outPath.string(), dsp::WavFormat::Float32, 1.0f,
                                          1024, {}, {}, {}, reverb, intensity);
    ASSERT_TRUE(half.ok) << half.error;
    Samples halfExported;
    ASSERT_NO_FATAL_FAILURE(readRawStereoFloatWav(outPath, halfExported));
    near(live(half.framesWritten, reverb, false, false, 191, intensity), halfExported,
         "SmartReverb half intensity Live/Float32 Export");
    const double halfWet = wetRms(halfExported);
    RecordProperty("steady_half_wet_rms", std::to_string(halfWet));
    EXPECT_NEAR(halfWet / wet, intensity, 3e-5);
}

TEST_F(LiveExportParityTest, T1ThreeTracksWithMasterReverb) {
    add(tone(0.1f), dsp::TrackRole::Vocal);
    add(tone(0.15f, 440), dsp::TrackRole::Keys);
    add(noise());
    for (auto &s : specs)
        s.reverbSend = 0.5f;
    specs[0].dynamicEqBandCount = 1;
    specs[1].unmaskMode = dsp::UnmaskingMode::StaticCarve;
    specs[1].staticCarveBandCount = 1;
    specs[2].eq.enabled = true;
    specs[2].eq.midGainDb = -3;
    dsp::StyleSnapshotData snapshot;
    snapshot.masterReverb.enabled = true;
    const auto reverb = dsp::reverbParamsFromSnapshot(snapshot);
    auto exported = offline(reverb, false, reverb.reverb);
    near(live(exported.size() / 2, reverb), exported);
    EXPECT_GT(rms(exported, rate, rate + rate / 2), 1e-5);
}

TEST_F(LiveExportParityTest, T2MasterReverbTailAndNestedParams) {
    add(noise());
    specs[0].reverbSend = 0.5f;
    dsp::SmartReverbParams reverb;
    reverb.reverb.enabled = true;
    const auto legacy = offline({}, false, reverb.reverb);
    const auto nested = offline(reverb);
    std::cout << "D1 legacy=" << db(rms(legacy, rate, rate + rate / 2))
              << " nested=" << db(rms(nested, rate, rate + rate / 2)) << " dBFS\n";
    EXPECT_GT(rms(nested, rate, rate + rate / 2), 1e-5);
    near(legacy, nested);
    near(live(nested.size() / 2, reverb), nested);
    near(nested, offline(reverb));
}

TEST_F(LiveExportParityTest, T3OverlappingClipsSumBeforeProcessing) {
    add(tone(std::pow(10.0f, -12.0f / 20.0f)));
    const auto single = offline();
    add(inputs[0]);
    specs[1].startFrame = rate / 2;
    specs[0].trackIndex = 0;
    specs[1].trackIndex = 0;
    const auto overlap = offline();
    const auto ratio = db(rms(overlap, rate / 2, rate) / rms(single, rate / 2, rate));
    std::cout << "D4 overlap=" << ratio << " dB\n";
    EXPECT_NEAR(ratio, 6.0206, 0.001);
    // A dynamic insert must see the summed waveform, not two independent detectors.
    specs[0].role = dsp::TrackRole::Vocal;
    specs[0].dynamicEqBandCount = 1;
    specs[1].role = specs[0].role;
    specs[1].dynamicEqBandCount = 1;
    const auto grouped = offline();
    Samples sum(rate + rate / 2);
    for (std::size_t i = 0; i < rate; ++i) {
        sum[i] += inputs[0][i];
        sum[i + rate / 2] += inputs[1][i];
    }
    specs.resize(1);
    inputs[0] = std::move(sum);
    near(live(grouped.size() / 2), grouped);
}

TEST_F(LiveExportParityTest, OverlappingClipsSumBeforeDynamicEq) {
    constexpr auto offset = rate / 2;
    constexpr auto frames = rate + offset;
    constexpr auto steadyBegin = rate * 3 / 4;
    add(tone(0.1f), dsp::TrackRole::Vocal);
    add(inputs.front(), dsp::TrackRole::Vocal);
    specs[1].startFrame = offset;
    for (auto &spec : specs) {
        spec.trackIndex = 0;
        spec.dynamicEqBandCount = 1;
        auto &band = spec.dynamicEqBands[0];
        band.thresholdDb = -19.0f; // Between the single and summed detector levels.
        band.ratio = 10.0f;
        band.attackMs = 1.0f;
        band.depthDb = -12.0f;
    }
    const auto exported = offline();
    ASSERT_EQ(exported.size(), frames * 2);

    Samples sum(frames);
    for (std::size_t i = 0; i < rate; ++i) {
        sum[i] += inputs[0][i];
        sum[offset + i] += inputs[1][i];
    }

    const auto second = specs[1];
    const auto secondInput = inputs[1];
    specs.resize(1);
    inputs.resize(1);
    auto independent = live(frames);
    auto independentDry = live(frames, {}, true);
    specs[0] = second;
    inputs[0] = secondInput;
    const auto secondProcessed = live(frames);
    const auto secondDry = live(frames, {}, true);
    for (std::size_t i = 0; i < independent.size(); ++i) {
        independent[i] += secondProcessed[i];
        independentDry[i] += secondDry[i];
    }

    specs[0].startFrame = 0;
    inputs[0] = std::move(sum);
    const auto summed = live(frames);
    const auto summedDry = live(frames, {}, true);
    const Samples *outputs[] = {&exported, &summed, &independent, &summedDry, &independentDry};
    for (const auto *pcm : outputs) {
        ASSERT_TRUE(std::all_of(pcm->begin(), pcm->end(),
                                [](float sample) { return std::isfinite(sample); }));
    }
    // Below threshold the independent inserts are transparent; the summed insert must cut.
    near(independent, independentDry);
    near(independentDry, summedDry);
    const auto maxDelta = [](const Samples &a, const Samples &b) {
        float result = 0;
        for (std::size_t i = 0; i < a.size(); ++i)
            result = std::max(result, std::abs(a[i] - b[i]));
        return result;
    };
    const auto aRms = rms(exported, steadyBegin, rate);
    const auto bRms = rms(summed, steadyBegin, rate);
    const auto cRms = rms(independent, steadyBegin, rate);
    ASSERT_GT(bRms, 0.0);
    const auto reductionDb = db(cRms / bRms);
    const auto ab = maxDelta(exported, summed);
    std::cout << "Overlap RMS A=" << aRms << " B=" << bRms << " C=" << cRms
              << "; max PCM delta A/B=" << ab << " A/C=" << maxDelta(exported, independent)
              << " B/C=" << maxDelta(summed, independent) << "; C/B=" << reductionDb << " dB\n";
    EXPECT_LE(ab, 2e-6f);
    EXPECT_GE(reductionDb, 1.0);
}

TEST_F(LiveExportParityTest, T4StyleBypassMatchesLive) {
    add(tone(0.2f), dsp::TrackRole::Keys);
    specs[0].unmaskMode = dsp::UnmaskingMode::StaticCarve;
    specs[0].staticCarveBandCount = 1;
    specs[0].staticCarveBands[0].gainDb = -9;
    const auto on = offline();
    const auto off = offline({}, true);
    near(live(off.size() / 2, {}, true), off);
    near(live(on.size() / 2), on);
    EXPECT_GT(db(rms(off, rate / 2, rate) / rms(on, rate / 2, rate)), 8.0);
}

TEST_F(LiveExportParityTest, T5KeysSidechainMatchesLive) {
    add(tone(std::pow(10.0f, -18.0f / 20.0f)), dsp::TrackRole::Vocal);
    add(tone(0.1264f), dsp::TrackRole::Keys);
    specs[0].params.pan = -1; // Left-only vocal; measure keys on the right.
    specs[1].params.pan = 1;
    specs[1].unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
    specs[1].unmaskBandCount = 1;
    specs[1].unmaskBands[0].thresholdDb = -36;
    specs[1].unmaskBands[0].maxReductionDb = -12;
    const auto with = offline();
    const auto liveWith = live(with.size() / 2);
    specs.erase(specs.begin());
    inputs.erase(inputs.begin());
    const auto without = offline();
    const auto liveWithout = live(without.size() / 2);
    near(with, liveWith);
    near(without, liveWithout);
    std::cout << "D3 live without=" << rms(liveWithout, rate / 2, rate, 1)
              << " with=" << rms(liveWith, rate / 2, rate, 1)
              << " export without=" << rms(without, rate / 2, rate, 1)
              << " with=" << rms(with, rate / 2, rate, 1) << '\n';
    EXPECT_LT(rms(with, rate / 2, rate, 1), rms(without, rate / 2, rate, 1) * 0.8);
}

TEST_F(LiveExportParityTest, SidechainLiveAndFloatExportAreBlockSizeIndependent) {
    constexpr std::size_t frames = 12357;
    Samples vocal(frames), keys(frames);
    for (std::size_t i = 0; i < frames; ++i) {
        vocal[i] = (i / 2203) % 2 ? 0.4f * std::sin(0.094f * i) : 0.0f;
        keys[i] = 0.2f * std::cos(0.094f * i);
    }
    add(std::move(vocal), dsp::TrackRole::Vocal);
    add(std::move(keys), dsp::TrackRole::Keys);
    specs[0].params.pan = -1;
    specs[1].params.pan = 1;
    specs[1].unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
    specs[1].unmaskBandCount = 1;
    specs[1].unmaskBands[0] = {720, 2, -24, 4, 2, 8, -10};
    const auto reference = live(frames, {}, false, false, 128);
    for (const std::size_t blockSize : {128, 191, 256, 1024, 4096}) {
        const auto label = std::to_string(blockSize);
        SCOPED_TRACE(label);
        const auto livePcm = live(frames, {}, false, false, blockSize);
        const auto exportPcm = offline({}, false, {}, blockSize);
        near(reference, livePcm, "SignalPath block=" + label);
        near(reference, exportPcm, "Float32 export block=" + label);
    }
}

TEST_F(LiveExportParityTest, SharedDryKeyIgnoresVocalInsert) {
    constexpr std::size_t muteFrame = 100 * block;
    constexpr std::size_t steady = muteFrame - 20 * block;
    add(tone(0.24f), dsp::TrackRole::Vocal);
    add(noise(), dsp::TrackRole::Keys);
    specs[0].params.gain = 0.75f;
    specs[0].params.pan = -1.0f;
    specs[0].reverbSend = 0;
    specs[1].params.pan = 1.0f;
    specs[1].reverbSend = 0.5f;
    specs[1].unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
    specs[1].unmaskBandCount = 1;
    specs[1].unmaskBands[0] = {1000.0f, 2.0f, -36.0f, 1.5f, 2.0f, 50.0f, -18.0f, true};
    auto snapshot = vintageWarmthReverb();
    snapshot.duckThresholdDb = -30.0f;
    snapshot.duckRatio = 2.0f;
    snapshot.duckReleaseMs = 60.0f;
    const auto reverb = dsp::reverbParamsFromSnapshot(snapshot);
    auto withoutDucking = reverb;
    withoutDucking.duckingEnabled = false;

    struct Render {
        Samples pcm;
        Samples key;
        Samples reduction;
    };
    const auto render = [&](std::size_t frames, const dsp::SmartReverbParams &settings,
                            std::size_t muteAt) {
        dsp::SignalPath path;
        path.prepare(rate);
        std::array<dsp::SignalPathTrack, 2> tracks{};
        std::array<std::array<float, 2 * block>, 2> buffers{};
        for (std::size_t i = 0; i < tracks.size(); ++i) {
            const auto &s = specs[i];
            auto &t = tracks[i];
            t.trackIndex = i;
            t.data = buffers[i].data();
            t.role = s.role;
            t.mix = s.params;
            t.eq = s.eq;
            t.eqActive = s.eq.enabled;
            t.reverbSend = s.reverbSend;
            t.dynamicEqBandCount = s.dynamicEqBandCount;
            t.dynamicEqBands[0] = s.dynamicEqBands[0];
            t.unmaskMode = s.unmaskMode;
            t.unmaskBandCount = s.unmaskBandCount;
            t.unmaskBands[0] = s.unmaskBands[0];
        }

        Render out;
        out.pcm.resize(2 * frames);
        for (std::size_t offset = 0; offset < frames; offset += block) {
            const auto count = std::min(block, frames - offset);
            tracks[0].mix.muted = specs[0].params.muted || offset >= muteAt;
            for (std::size_t i = 0; i < tracks.size(); ++i) {
                tracks[i].numFrames = count;
                for (std::size_t f = 0; f < count; ++f) {
                    const float sample = offset + f < rate ? inputs[i][offset + f] : 0.0f;
                    buffers[i][2 * f] = buffers[i][2 * f + 1] = sample;
                }
            }
            path.process(tracks, out.pcm.data() + 2 * offset, count, 1.0f, {}, settings);
            const auto key = path.lastDryVocalKey();
            out.key.insert(out.key.end(), key.begin(), key.end());
            out.reduction.push_back(path.lastUnmaskReductionDb());
        }
        return out;
    };
    const auto wetOnly = [](std::span<const float> mix, const Samples &dry) {
        Samples wet(mix.begin(), mix.end());
        for (std::size_t i = 0; i < wet.size(); ++i)
            wet[i] -= dry[i];
        return wet;
    };
    const auto renderWithParity = [&](std::string_view label) {
        const auto exported = offline(reverb);
        EXPECT_GT(exported.size(), 2 * rate); // Include the tail in the parity check.
        auto played = render(exported.size() / 2, reverb, exported.size() / 2);
        near(played.pcm, exported, label);
        return played;
    };

    const auto plain = renderWithParity("Live/Float32 Export, plain Vocal");
    ASSERT_GE(plain.pcm.size(), 2 * rate);
    const auto plainDry = render(rate, {}, rate);
    const auto plainWet = wetOnly(std::span(plain.pcm).first(2 * rate), plainDry.pcm);

    auto &vocal = specs[0];
    vocal.dynamicEqBandCount = 1;
    vocal.dynamicEqBands[0] = {1000.0f, 2.0f, -40.0f, 4.0f, 2.0f, 50.0f, -9.0f, true};
    vocal.eq.enabled = true;
    vocal.eq.midFreqHz = 1000.0f;
    vocal.eq.midGainDb = -9.0f;
    const auto inserted = renderWithParity("Live/Float32 Export, both Vocal inserts");
    ASSERT_GE(inserted.pcm.size(), 2 * rate);
    const auto insertDry = render(rate, {}, rate);
    const auto insertWet = wetOnly(std::span(inserted.pcm).first(2 * rate), insertDry.pcm);
    EXPECT_LT(rms(insertDry.pcm, steady, muteFrame), 0.5 * rms(plainDry.pcm, steady, muteFrame));
    near(plain.key, inserted.key, "Dry-key PCM, plain vs inserts");
    EXPECT_EQ(plain.reduction, inserted.reduction);
    std::cout << "Plain/inserts key RMS=" << rms(plain.key, steady, muteFrame) << '/'
              << rms(inserted.key, steady, muteFrame)
              << ", Keys reduction=" << plain.reduction[steady / block] << '/'
              << inserted.reduction[steady / block] << " dB\n";
    EXPECT_LT(inserted.reduction[steady / block], -2.0f);
    near(plainWet, insertWet, "Ducked wet PCM, plain vs inserts");

    const auto muted = render(rate, reverb, muteFrame);
    const auto mutedDry = render(rate, {}, muteFrame);
    const auto mutedWet = wetOnly(muted.pcm, mutedDry.pcm);
    const auto unduckedWet = wetOnly(render(rate, withoutDucking, muteFrame).pcm, mutedDry.pcm);
    const auto duckDb = [&](const Samples &wet, std::size_t begin, std::size_t end) {
        const auto reference = rms(unduckedWet, begin, end, 1);
        EXPECT_GT(reference, 1e-5);
        return db(rms(wet, begin, end, 1) / reference);
    };
    const double before = duckDb(mutedWet, steady, muteFrame);
    const double early = duckDb(mutedWet, muteFrame, muteFrame + block);
    const double released = duckDb(mutedWet, rate - 20 * block, rate);
    std::cout << "Ducking dB, plain=" << duckDb(plainWet, steady, muteFrame)
              << " inserts=" << duckDb(insertWet, steady, muteFrame) << " before mute=" << before
              << " first muted block=" << early << " after release=" << released << '\n';
    EXPECT_LT(before, -2.0);
    EXPECT_LT(early, -1.0); // The detector must not reset at mute.
    EXPECT_EQ(rms(muted.key, muteFrame, rate), 0.0);
    EXPECT_NEAR(released, 0.0, 0.001);

    vocal.params.muted = true;
    const auto alwaysMuted = renderWithParity("Live/Float32 Export, muted Vocal");
    EXPECT_EQ(rms(alwaysMuted.key, 0, rate), 0.0);
}

TEST_F(LiveExportParityTest, UnmaskingAffectsOnlyKeysBus) {
    add(tone(0.24f, 187.5f), dsp::TrackRole::Vocal);
    add(tone(0.19f, 937.5f), dsp::TrackRole::Keys);
    add(tone(0.16f, 984.375f), dsp::TrackRole::Keys);
    add(tone(0.12f, 1343.75f), dsp::TrackRole::Other);
    const std::array gains{0.41f, 0.65f, 0.82f, 0.69f};
    const std::array pans{-0.56f, -0.21f, 0.72f, 0.32f};
    const dsp::SidechainBandConfig band{937.5f, 1.6f, -36.0f, 4.0f, 16.0f, 50.0f, -12.0f, true};
    for (std::size_t i = 0; i < specs.size(); ++i) {
        specs[i].params.gain = gains[i];
        specs[i].params.pan = pans[i];
        // Even if the preset bands are supplied for non-Keys tracks, their audio
        // must stay dry. Each Keys track carries the same style snapshot.
        specs[i].unmaskMode = dsp::UnmaskingMode::SidechainDynamic;
        specs[i].unmaskBandCount = 1;
        specs[i].unmaskBands[0] = band;
    }
    specs[2].eq.enabled = true;
    specs[2].eq.midFreqHz = 984.375f;
    specs[2].eq.midGainDb = 5.0f;

    auto eqKeys = inputs[2];
    dsp::ChannelEq eq;
    eq.prepare(rate);
    eq.setParams(specs[2].eq);
    eq.processMonoInPlace(eqKeys.data(), rate);

    const dsp::Mixer mixer;
    Samples dryKeys(rate * 2);
    Samples dryNonKeys(rate * 2);
    const std::array keysViews{dsp::TrackBufferView{inputs[1].data(), 1, rate},
                               dsp::TrackBufferView{eqKeys.data(), 1, rate}};
    const std::array nonKeysViews{dsp::TrackBufferView{inputs[0].data(), 1, rate},
                                  dsp::TrackBufferView{inputs[3].data(), 1, rate}};
    mixer.mixBlock(keysViews, std::array{specs[1].params, specs[2].params}, dryKeys.data(), rate);
    mixer.mixBlock(nonKeysViews, std::array{specs[0].params, specs[3].params}, dryNonKeys.data(),
                   rate);

    dsp::SidechainUnmasker reference;
    reference.prepare(rate);
    reference.setMode(dsp::UnmaskingMode::SidechainDynamic);
    reference.updateSidechainBands(&band, 1);
    auto carvedKeys = dryKeys;
    for (std::size_t offset = 0; offset < rate; offset += block) {
        const auto count = std::min(block, rate - offset);
        std::array<float, 2 * block> vocalKey{};
        for (std::size_t f = 0; f < count; ++f) {
            vocalKey[2 * f] = vocalKey[2 * f + 1] = inputs[0][offset + f] * gains[0];
        }
        reference.processStereoInPlace(vocalKey.data(), carvedKeys.data() + offset * 2, count);
    }
    const auto withVocalAndOther = [&dryNonKeys](Samples keys) {
        for (std::size_t i = 0; i < keys.size(); ++i)
            keys[i] += dryNonKeys[i];
        return keys;
    };
    const auto dryMaster = withVocalAndOther(dryKeys);
    const auto expected = withVocalAndOther(carvedKeys);
    const auto rendered = live(rate);
    const auto exported = offline();
    near(live(rate, {}, true), dryMaster, "Live bypass vs dry master");
    near(offline({}, true), dryMaster, "Export bypass vs dry master");
    near(rendered, expected, "Live vs summed Keys reference");
    near(exported, expected, "Export vs summed Keys reference");
    near(rendered, exported, "Live vs Export");

    for (std::size_t i = 1; i <= 2; ++i)
        specs[i].params.gain = 0.0f;
    near(live(rate), dryNonKeys, "Live Vocal + Other");
    near(offline(), dryNonKeys, "Export Vocal + Other");
    for (std::size_t channel = 0; channel < 2; ++channel) {
        const auto keysRms = [&](Samples master) {
            for (std::size_t i = 0; i < master.size(); ++i)
                master[i] -= dryNonKeys[i];
            return rms(master, rate / 2, rate, channel);
        };
        const double dry = rms(dryKeys, rate / 2, rate, channel);
        const double liveRms = keysRms(rendered);
        const double exportRms = keysRms(exported);
        std::cout << "Keys channel " << channel << " RMS: dry=" << dry
                  << ", reference=" << rms(carvedKeys, rate / 2, rate, channel)
                  << ", Live=" << liveRms << ", Export=" << exportRms << '\n';
        EXPECT_LT(liveRms, 0.8 * dry);
        EXPECT_LT(exportRms, 0.8 * dry);
    }

    // Rev leaves each track at its post-fader tap, before the dry Keys bus.
    specs[1].params.gain = gains[1];
    specs[2].params.gain = gains[2];
    specs[1].reverbSend = 0.35f;
    specs[2].reverbSend = 0.8f;
    dsp::SmartReverbParams reverb;
    reverb.masterReverb.enabled = true;
    auto wetWithUnmasking = live(rate, reverb);
    auto wetWithoutUnmasking = live(rate, reverb, true);
    for (std::size_t i = 0; i < rendered.size(); ++i) {
        wetWithUnmasking[i] -= rendered[i];
        wetWithoutUnmasking[i] -= dryMaster[i];
    }
    EXPECT_GT(rms(wetWithoutUnmasking, rate / 2, rate), 1e-4);
    near(wetWithUnmasking, wetWithoutUnmasking, "Rev return with vs without unmasking");
}

TEST_F(LiveExportParityTest, FactorySmartReverbPresetsHaveCalibratedWetLevels) {
    struct FactoryPreset {
        std::string_view name;
        dsp::StyleSnapshotData snapshot;
        dsp::SignalPathTrack vocal;
    };
    std::vector<FactoryPreset> presets;
#include "FactorySmartReverbPresets.inc"
    struct Calibration {
        std::string_view name;
        float beforeDb;
        float afterDb;
        double wetDryDb;
    };
    constexpr Calibration expected[] = {{"intimate_vocal", -14.0f, -7.0f, -27.92},
                                        {"vintage_warmth", -12.0f, -3.0f, -16.01},
                                        {"wide_ambient", -12.0f, 2.0f, -14.49}};
    ASSERT_EQ(presets.size(), std::size(expected));

    // T5-R4: four seconds of LCG noise, followed by three seconds of silence
    // inside the clip so both renderers keep the send active through the tail.
    constexpr auto noiseFrames = 4 * rate;
    Samples input(7 * rate);
    std::uint32_t seed = 1;
    for (auto &sample : std::span(input).first(noiseFrames)) {
        seed = seed * 1664525U + 1013904223U;
        sample = 0.45f * (static_cast<float>(seed >> 8) / 8388608.0f - 1.0f);
    }
    add(std::move(input), dsp::TrackRole::Vocal);
    ASSERT_EQ(specs.size(), 1);
    auto &spec = specs.front();
    for (std::size_t i = 0; i < presets.size(); ++i) {
        const auto &calibration = expected[i];
        const auto &preset = presets[i];
        SCOPED_TRACE(preset.name);
        ASSERT_EQ(preset.name, calibration.name);
        spec.dynamicEqBandCount = preset.vocal.dynamicEqBandCount;
        std::copy_n(preset.vocal.dynamicEqBands, spec.dynamicEqBandCount, spec.dynamicEqBands);
        dsp::StyleSnapshot publisher;
        publisher.publish(preset.snapshot);
        const auto snapshot = publisher.load();
        ASSERT_FLOAT_EQ(snapshot.wetGainDb, calibration.afterDb);
        const auto tuned = dsp::reverbParamsFromSnapshot(snapshot);
        ASSERT_TRUE(tuned.enabled);
        EXPECT_FLOAT_EQ(tuned.reverb.returnGain, std::pow(10.0f, calibration.afterDb / 20.0f));

        spec.reverbSend = 0.0f;
        const auto dry = live(7 * rate, tuned);
        spec.reverbSend = 1.0f;
        auto baseline = snapshot;
        baseline.wetGainDb = calibration.beforeDb;
        const auto before = live(7 * rate, dsp::reverbParamsFromSnapshot(baseline));
        const auto after = live(7 * rate, tuned);
        const auto exported = offline(tuned);
        ASSERT_GE(exported.size(), after.size());
        near(after, std::span(exported).first(after.size()), preset.name);

        const auto wetDryDb = [&](const Samples &mix) {
            double wetEnergy = 0.0;
            double dryEnergy = 0.0;
            for (std::size_t sample = 2 * rate; sample < 2 * noiseFrames; ++sample) {
                const double wet = mix[sample] - dry[sample];
                wetEnergy += wet * wet;
                dryEnergy += static_cast<double>(dry[sample]) * dry[sample];
            }
            return db(std::sqrt(wetEnergy / dryEnergy));
        };
        const double beforeDb = wetDryDb(before);
        const double afterDb = wetDryDb(after);
        std::cout << preset.name << " wet/dry before=" << beforeDb << " after=" << afterDb << '\n';
        EXPECT_NEAR(afterDb, calibration.wetDryDb, 0.1);
        EXPECT_NEAR(afterDb - beforeDb, calibration.afterDb - calibration.beforeDb, 0.1);
    }
}
TEST_F(LiveExportParityTest, FactoryStyleThresholdsRespondAtNominalInputLevel) {
    const auto script =
        std::filesystem::path(__FILE__).parent_path() / "FactorySmartReverbPresets.py";
    std::string command = "python3 '";
    for (const char ch : script.string()) {
        if (ch == '\'')
            command += "'\\''";
        else
            command += ch;
    }
    command += "' --threshold-bands";
    const auto closePipe = [](std::FILE *stream) { pclose(stream); };
    std::unique_ptr<std::FILE, decltype(closePipe)> pipe(popen(command.c_str(), "r"), closePipe);
    ASSERT_NE(pipe, nullptr);
    std::string rows;
    std::array<char, 256> line{};
    while (std::fgets(line.data(), line.size(), pipe.get()))
        rows += line.data();
    ASSERT_EQ(pclose(pipe.release()), 0);

    struct Expected {
        std::string_view preset;
        std::string_view section;
        float frequency;
        float oldThreshold;
        double pcmGain;
    };
    constexpr Expected targets[]{
        {"intimate_vocal", "vocalDynamicEq", 7500, -18, -1.047},
        {"dry_punchy", "vocalDynamicEq", 3000, -18, -0.758},
        {"intimate_vocal", "synthUnmasking", 720, -18, -1.230},
        {"intimate_vocal", "synthUnmasking", 1240, -18, -1.107},
        {"dry_punchy", "synthUnmasking", 720, -16, -0.819},
    };
    std::istringstream input(rows);
    std::string preset, section;
    float frequency, q, threshold, ratio, attack, release, limit;
    std::array<int, std::size(targets)> matched{};
    while (input >> preset >> section >> frequency >> q >> threshold >> ratio >> attack >>
           release >> limit) {
        for (std::size_t index = 0; index < std::size(targets); ++index) {
            const auto &target = targets[index];
            if (preset != target.preset || section != target.section ||
                frequency != target.frequency)
                continue;
            ++matched[index];
            SCOPED_TRACE(::testing::Message() << preset << ' ' << section << ' ' << frequency);
            const bool isEq = section == "vocalDynamicEq";
            const auto measure = [&](float testThreshold, int peakDb) {
                dsp::DynamicBiquadEQ eq(static_cast<double>(rate), 1);
                eq.prepare(block);
                const dsp::DynamicBandConfig eqBand{frequency, q,       testThreshold, ratio,
                                                    attack,    release, limit};
                eq.setBands(&eqBand, 1);
                dsp::SidechainUnmasker unmasker;
                unmasker.prepare(rate);
                unmasker.setMode(dsp::UnmaskingMode::SidechainDynamic);
                const dsp::SidechainBandConfig sideBand{frequency, q,       testThreshold, ratio,
                                                        attack,    release, limit};
                unmasker.setSidechainBands(&sideBand, 1);
                constexpr int warmup = 500;
                constexpr int measurement = 16;
                const double amplitude = std::pow(10.0, peakDb / 20.0);
                const double step = 2.0 * std::numbers::pi * frequency / rate;
                double dryEnergy = 0.0, wetEnergy = 0.0;
                for (int b = 0; b < warmup + measurement; ++b) {
                    std::array<float, block> mono{};
                    std::array<float, 2 * block> vocal{}, keys{};
                    for (std::size_t frame = 0; frame < block; ++frame) {
                        const auto position = b * block + frame;
                        const double phase = step * (isEq ? position : position % rate);
                        mono[frame] = static_cast<float>(amplitude * std::sin(phase));
                        vocal[2 * frame] = vocal[2 * frame + 1] = mono[frame];
                        keys[2 * frame] = keys[2 * frame + 1] =
                            static_cast<float>(0.25 * std::cos(phase));
                        if (b >= warmup) {
                            const double dry = isEq ? mono[frame] : keys[2 * frame];
                            dryEnergy += dry * dry;
                        }
                    }
                    if (isEq)
                        eq.processMonoInPlace(mono.data(), block);
                    else
                        unmasker.processStereoInPlace(vocal.data(), keys.data(), block);
                    const float applied =
                        isEq ? eq.lastBandReductionDb(0) : unmasker.lastBandAppliedGainDb(0);
                    if (!(applied >= limit && applied <= 0.0f)) {
                        ADD_FAILURE() << "Gain outside protective interval: " << applied;
                        break;
                    }
                    if (b >= warmup) {
                        for (std::size_t frame = 0; frame < block; ++frame) {
                            const double wet = isEq ? mono[frame] : keys[2 * frame];
                            wetEnergy += wet * wet;
                        }
                    }
                }
                return 10.0 * std::log10(wetEnergy / dryEnergy);
            };
            const double nominal = measure(threshold, -18);
            const double previous = measure(target.oldThreshold, -18);
            const double quiet = measure(threshold, -36);
            const double stress = measure(threshold, 0);
            std::cout << preset << ' ' << section << ' ' << frequency << " Hz: nominal=" << nominal
                      << " dB, old=" << previous << " dB, quiet=" << quiet
                      << " dB, stress=" << stress << " dB\n";
            EXPECT_NEAR(nominal, target.pcmGain, 0.1);
            EXPECT_NEAR(previous, 0.0, 0.01);
            EXPECT_NEAR(quiet, 0.0, 0.01);
            EXPECT_NEAR(stress, limit, 0.01);
        }
    }
    ASSERT_TRUE(input.eof());
    for (const int count : matched)
        EXPECT_EQ(count, 1);
}

TEST(StyleSnapshotPublicationTest, ConcurrentMasterReverbSnapshotsStayCoherent) {
    dsp::StyleSnapshot publisher;
    std::atomic<bool> done{false};
    std::atomic<bool> start{false};
    std::thread writer([&] {
        while (!start.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        for (std::uint64_t i = 1; i <= 100000; ++i) {
            dsp::StyleSnapshotData value;
            value.version = i;
            value.masterReverb.roomSize = static_cast<float>(i);
            value.masterReverb.damping = -static_cast<float>(i);
            value.wetGainDb = static_cast<float>(i);
            publisher.publish(value);
        }
        done.store(true, std::memory_order_release);
    });
    start.store(true, std::memory_order_release);
    std::uint64_t previous = 0;
    do {
        const auto value = publisher.load();
        EXPECT_GE(value.version, previous);
        if (value.version != 0) {
            EXPECT_EQ(value.masterReverb.roomSize, static_cast<float>(value.version));
            EXPECT_EQ(value.masterReverb.damping, -static_cast<float>(value.version));
            EXPECT_EQ(value.wetGainDb, static_cast<float>(value.version));
        }
        previous = value.version;
    } while (!done.load(std::memory_order_acquire));
    writer.join();
    EXPECT_EQ(publisher.load().version, 100000U);
}
} // namespace
