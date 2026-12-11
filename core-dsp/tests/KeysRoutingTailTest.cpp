#include "dsp/m5/KeysRoleRouting.h"
#include "dsp/m5/KeysTailRenderer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <numbers>
#include <thread>
#include <utility>

namespace {
using namespace dsp::m5;
using dsp::ReverbMode;
using Status = RenderedWetStatus;

ModulationTimeline pitchTimeline(std::int64_t size, std::int64_t loss, double cents = 25) {
    constexpr std::uint64_t revision = 7;
    std::vector<ModulationFrame> frames;
    for (std::int64_t sample = 2048; sample <= size; sample += 512) {
        auto f = ModulationFrame::neutral();
        f.revision = revision;
        f.frameIndex = sample;
        if (sample < loss) {
            f.voiced = true;
            f.freqHz = static_cast<float>(440 * std::exp2(cents / 1200));
            f.pitchConfidence = 0.95f;
            f.midiNote = 69;
            f.validFlags = ModulationFrame::ValidPitch;
        }
        frames.push_back(f);
    }
    return ModulationTimeline::fromFrames({.revision = revision, .sourceLength = size},
                                          std::move(frames));
}

KeysWetConfig stereoConfig() {
    KeysWetConfig cfg;
    cfg.reverb.masterReverb.enabled = true;
    return cfg;
}

KeysWetRenderRequest request(std::span<const float> input, std::int64_t end, int rate = 48000) {
    return {{.keysRevision = 1, .settingsRevision = 2, .endSample = end, .sampleRate = rate},
            input,
            {},
            nullptr,
            nullptr,
            stereoConfig(),
            {}};
}

std::vector<float> readAll(const KeysWetRenderResult &render) {
    EXPECT_EQ(render.status, Status::Ready);
    if (!render.timeline)
        return {};
    const auto &id = render.timeline->identity();
    std::vector<float> pcm(2 * (id.endSample - id.startSample));
    const RenderedWetReader reader(render.timeline.get());
    for (auto first = id.startSample; first < id.endSample; first += 4096) {
        const auto count = std::min<std::int64_t>(4096, id.endSample - first);
        EXPECT_EQ(
            reader.read(id, first, std::span(pcm).subspan(2 * (first - id.startSample), 2 * count)),
            Status::Ready);
    }
    return pcm;
}

TEST(KeysRoleRoutingTest, OverlapOffsetRawParityAndProtectedBass) {
    KeysRoleRouting routing;
    ASSERT_TRUE(routing.prepare(8));
    const std::array<float, 4> mono{1, 2, 3, 4};
    const std::array<float, 6> processed{1, 2, 3, 4, 5, 6};
    const std::array clips{
        KeysMixInput{mono, 1, 1, KeysClipRole::Riff, KeysMixSemantics::Raw, {0.5f, -0.25f}},
        KeysMixInput{processed, 2, 2, KeysClipRole::Bass, KeysMixSemantics::PostInsert, {0, 1}},
    };
    std::array<float, 16> bass{}, riff{}, sum{};
    const KeysRoleOutputs output{bass, riff, sum};
    ASSERT_TRUE(routing.apply(clips, 0, output));
    const auto originalRiff = riff;
    const auto originalBass = bass;
    dsp::Mixer mixer;
    const dsp::TrackBufferView view{mono.data(), 1, mono.size()};
    std::array<float, 8> reference{};
    mixer.mixBlock({&view, 1}, {&clips[0].mix, 1}, reference.data(), mono.size());
    EXPECT_TRUE(std::equal(reference.begin(), reference.end(), riff.begin() + 2));
    EXPECT_TRUE(std::equal(processed.begin(), processed.end(), bass.begin() + 4));
    KeysRiffPolicy policy{.vocalCutDb = -12, .expectedRevision = 42};
    policy.vocal.revision = 42;
    policy.vocal.validFlags = ModulationFrame::ValidEnvelope;
    policy.vocal.vocalEnvelope = 1;
    ASSERT_TRUE(routing.apply(clips, 0, output, policy));
    EXPECT_EQ(bass, originalBass);
    for (std::size_t i = 0; i < sum.size(); ++i) {
        EXPECT_FLOAT_EQ(riff[i], originalRiff[i] * dsp::dbToLinear(-12));
        EXPECT_FLOAT_EQ(sum[i], bass[i] + riff[i]);
    }
    policy.vocal.revision = 41;
    ASSERT_TRUE(routing.apply(clips, 0, output, policy));
    EXPECT_EQ(riff, originalRiff);
    std::array<float, 16> splitBass{}, splitRiff{}, splitSum{};
    for (int first : {0, 3}) {
        const auto count = first == 0 ? 6 : 10;
        ASSERT_TRUE(routing.apply(clips, first,
                                  {std::span(splitBass).subspan(2 * first, count),
                                   std::span(splitRiff).subspan(2 * first, count),
                                   std::span(splitSum).subspan(2 * first, count)}));
    }
    EXPECT_EQ(splitBass, bass);
    EXPECT_EQ(splitRiff, riff);
    EXPECT_EQ(splitSum, sum);
}

TEST(KeysRoleRoutingTest, SoloMuteAndAtomicValidation) {
    KeysRoleRouting routing;
    ASSERT_TRUE(routing.prepare(2));
    const std::array pcm{1.0f, 2.0f, 3.0f, 4.0f};
    std::array clips{KeysMixInput{pcm}, KeysMixInput{pcm, 0, 2, KeysClipRole::Bass}};
    std::array<float, 4> bass{}, riff{}, sum{};
    const KeysRoleOutputs output{bass, riff, sum};
    clips[0].mix.muted = true;
    ASSERT_TRUE(routing.apply(clips, 0, output));
    EXPECT_EQ(bass, pcm);
    EXPECT_EQ(riff, (std::array<float, 4>{}));
    clips[0].mix.solo = true;
    ASSERT_TRUE(routing.apply(clips, 0, output));
    EXPECT_EQ(riff, pcm);
    EXPECT_EQ(bass, (std::array<float, 4>{}));
    clips[0].channels = 3;
    EXPECT_FALSE(routing.apply(clips, 0, output));
    EXPECT_EQ(sum, pcm);
    clips[0].channels = 2;
    EXPECT_FALSE(routing.apply(clips, 0, {bass, riff, riff}));
    EXPECT_EQ(riff, pcm);
    clips[0].mix.solo = false;
    ASSERT_TRUE(routing.apply(clips, 0, output, {.anyProjectSolo = true}));
    EXPECT_EQ(sum, (std::array<float, 4>{}));
}

TEST(KeysTailControlTest, ExactAcquisitionHoldAndT95AtBothRates) {
    constexpr int loss = 2048 + 64 * 512;
    const auto timeline = pitchTimeline(50000, loss);
    ASSERT_TRUE(timeline.valid()) << timeline.error();
    for (const int rate : {44100, 48000}) {
        SCOPED_TRACE(rate);
        KeysTailControl control;
        ASSERT_TRUE(control.prepare({}, rate, &timeline, 7));
        const auto acquired = KeysTailControl::projectSample(3072, rate);
        ASSERT_TRUE(control.advanceTo(acquired - 1));
        EXPECT_EQ(control.tick(), 0);
        EXPECT_NEAR(control.tick(), 20, 0.001);
        const auto heldThrough = KeysTailControl::projectSample(loss, rate) + 4 * rate / 10;
        ASSERT_TRUE(control.advanceTo(heldThrough));
        EXPECT_NEAR(control.currentCents(), 20, 0.001);
        const auto releaseSamples = 12 * rate / 100;
        ASSERT_TRUE(control.advanceTo(heldThrough + releaseSamples));
        EXPECT_NEAR(control.currentCents(), 1, 0.0001);
        ASSERT_TRUE(control.advanceTo(heldThrough + 5 * rate));
        EXPECT_EQ(control.currentCents(), 0);
    }
}

TEST(KeysTailControlTest, ValidationNeutralClampsAndHistoryReplay) {
    const auto timeline = pitchTimeline(27000, 12000, -43);
    ASSERT_TRUE(timeline.valid());
    KeysTailControl a, b;
    KeysTailReturnConfig cfg;
    cfg.maxShiftCents = 15;
    ASSERT_TRUE(a.prepare(cfg, 44100, &timeline, 7));
    ASSERT_TRUE(b.prepare(cfg, 44100, &timeline, 7));
    const auto start = KeysTailControl::projectSample(10000, 44100);
    ASSERT_TRUE(a.advanceTo(start));
    for (int i = 0; i < start; ++i)
        b.tick();
    EXPECT_EQ(a.tick(), b.tick());
    EXPECT_EQ(a.currentCents(), -15);
    auto invalid = cfg;
    invalid.returnLevelDb = -25;
    EXPECT_FALSE(a.prepare(invalid, 44100, &timeline, 7));
    EXPECT_FALSE(a.prepare(cfg, 32000, &timeline, 7));
    EXPECT_EQ(a.tick(), b.tick());
    ASSERT_TRUE(a.prepare(cfg, 44100, &timeline, 8));
    ASSERT_TRUE(a.advanceTo(start));
    EXPECT_EQ(a.tick(), 0);
    cfg.followAmount01 = 0;
    ASSERT_TRUE(a.prepare(cfg, 44100, &timeline, 7));
    ASSERT_TRUE(a.advanceTo(start));
    EXPECT_EQ(a.tick(), 0);
}

TEST(KeysWetRoutingTest, BoundedGenerationsAndAtomicRejection) {
    const auto config = stereoConfig();
    KeysWetRouting routing(48000);
    std::optional<KeysWetRouting::Generation> retired;
    ASSERT_TRUE(routing.update(0, &config, 48, retired));
    EXPECT_FALSE(retired);
    ASSERT_TRUE(routing.update(1, nullptr, -1, retired));
    EXPECT_FALSE(retired);
    for (int i = 2; i <= 4; ++i) {
        ASSERT_TRUE(routing.update(i, nullptr, 48 + i, retired));
        ASSERT_TRUE(retired);
        EXPECT_EQ(retired->retireSample, i);
    }
    EXPECT_FALSE(routing.update(5, nullptr, 60, retired));
    ASSERT_TRUE(retired);
    EXPECT_EQ(retired->retireSample, 4);
    EXPECT_EQ(KeysWetRouting::retirementGain(*retired, 4), 1);
    EXPECT_NEAR(KeysWetRouting::retirementGain(*retired, 2884), 0.5, 1e-15);
    EXPECT_EQ(KeysWetRouting::retirementGain(*retired, 5764), 0);
    ASSERT_TRUE(routing.update(5762, nullptr, 60, retired));
    ASSERT_TRUE(retired);
    EXPECT_EQ(retired->startSample, 4);
}

TEST(KeysTailRendererTest, IsolatedLegacyStereoAndStyleAB) {
    constexpr int frames = 12000;
    const std::array pulse{0.5f, -0.2f};
    auto r = request(pulse, frames);
    r.initial.reverb.enabled = true;
    r.initial.reverb.reverb.enabled = true;
    r.initial.styleBypass = true;
    r.initial.tailEnabled = true;
    ASSERT_EQ(dsp::effectiveReverbMode(r.initial.reverb, true), ReverbMode::Stereo);
    auto bypass = readAll(KeysTailRenderer::render(r));
    ASSERT_EQ(bypass.size(), 2 * frames);
    std::vector<float> baseline(2 * frames);
    std::copy(pulse.begin(), pulse.end(), baseline.begin());
    dsp::StereoReverb direct;
    direct.setParams(r.initial.reverb.masterReverb);
    direct.prepare(48000);
    direct.processWetStereoInPlace(baseline.data(), frames);
    EXPECT_EQ(bypass, baseline);
    r.initial.styleBypass = false;
    r.initial.reverb.enabled = false;
    r.initial.tailEnabled = false;
    EXPECT_EQ(readAll(KeysTailRenderer::render(r)), baseline);
    EXPECT_EQ(bypass.front(), 0);
    EXPECT_NE(*std::max_element(bypass.begin(), bypass.end()), 0);
}

TEST(KeysTailRendererTest, SmartIsExclusiveAndDuckKeyIsNotInReturn) {
    constexpr int frames = 15000;
    const std::array pulse{1.0f, 1.0f};
    const std::vector<float> detector(2 * frames, 0.75f);
    auto r = request(pulse, frames);
    r.identity.duckKeyRevision = 4;
    r.duckKey = detector;
    r.initial.reverb.enabled = true;
    r.initial.reverb.reverb.enabled = true;
    auto actual = readAll(KeysTailRenderer::render(r));
    std::vector<float> expected(2 * frames);
    std::copy(pulse.begin(), pulse.end(), expected.begin());
    dsp::SmartReverb direct;
    direct.setParams(r.initial.reverb);
    direct.prepare(48000);
    direct.processWetStereoInPlace(detector.data(), expected.data(), frames);
    EXPECT_EQ(actual, expected);
    const std::array silence{0.0f, 0.0f};
    r.keysSend = silence;
    actual = readAll(KeysTailRenderer::render(r));
    EXPECT_TRUE(std::all_of(actual.begin(), actual.end(), [](float x) { return x == 0; }));
}

TEST(KeysTailRendererTest, TailFiltersAndReturnLevelHaveExpectedResponse) {
    constexpr int frames = 32000;
    const std::array pulse{1.0f, 1.0f};
    auto r = request(pulse, frames);
    const auto wet = readAll(KeysTailRenderer::render(r));
    r.initial.tailEnabled = true;
    const auto tail = readAll(KeysTailRenderer::render(r));
    ASSERT_EQ(wet.size(), tail.size());
    ASSERT_EQ(tail.size(), 2 * frames);

    const auto magnitude = [](const auto &signal, int frequency) {
        double re = 0, im = 0;
        for (int i = 0; i < frames; ++i) {
            const double phase = 2 * std::numbers::pi * frequency * i / 48000;
            re += signal[2 * i] * std::cos(phase);
            im += signal[2 * i] * std::sin(phase);
        }
        return std::hypot(re, im);
    };
    dsp::BiquadFilter hpf, lpf;
    hpf.configure(dsp::BiquadType::HighPass, 48000, 250, std::numbers::sqrt2 / 2);
    lpf.configure(dsp::BiquadType::LowPass, 48000, 6000, std::numbers::sqrt2 / 2);
    for (const int frequency : {60, 1000, 12000}) {
        const auto unfiltered = magnitude(wet, frequency);
        ASSERT_GT(unfiltered, 0.001);
        const auto ratio = magnitude(tail, frequency) / unfiltered;
        const auto expected = hpf.magnitudeAt(frequency, 48000) *
                              lpf.magnitudeAt(frequency, 48000) * dsp::dbToLinear(-6);
        EXPECT_NEAR(ratio, expected, 0.004) << frequency;
    }
}

TEST(KeysTailRendererTest, BassChangeEqualsExplicitRetirementAndKeepsOldTail) {
    constexpr int frames = 16000;
    constexpr int boundary = 8704;
    const HarmonicContextTimeline::Config cfg{.sourceLength = frames, .revision = 9};
    std::vector<HarmonicContextFrame> harmonic(*HarmonicContextTimeline::frameCountFor(cfg));
    for (std::size_t i = 0; i < harmonic.size(); ++i) {
        harmonic[i].revision = 9;
        harmonic[i].frameIndex = HarmonicContextTimeline::kWindow +
                                 static_cast<std::int64_t>(i) * HarmonicContextTimeline::kHop;
        harmonic[i].validFlags = HarmonicContextFrame::ValidBass;
        harmonic[i].bassMidiNote = i == 0 ? 48 : 55;
    }
    const auto context = HarmonicContextTimeline::create(cfg, std::move(harmonic));
    ASSERT_TRUE(context);
    std::vector<float> impulse(2 * (boundary + 20));
    impulse[2 * (boundary - 1300)] = 1;
    auto r = request(impulse, frames);
    r.identity.harmonicRevision = 9;
    r.harmonic = &*context;
    const auto detected = readAll(KeysTailRenderer::render(r));
    ASSERT_EQ(detected.size(), 2 * frames);
    r.identity.harmonicRevision = 0;
    r.harmonic = nullptr;
    const std::array change{KeysWetChange{boundary, r.initial}};
    r.changes = change;
    EXPECT_EQ(readAll(KeysTailRenderer::render(r)), detected);
    r.changes = {};
    const auto full = readAll(KeysTailRenderer::render(r));
    ASSERT_EQ(full.size(), detected.size());
    EXPECT_TRUE(std::equal(detected.begin(), detected.begin() + 2 * boundary, full.begin()));
    const KeysWetRouting::Generation old{r.initial, 0, boundary, 5760};
    double energy = 0;
    for (int i = boundary; i < frames; ++i) {
        const auto gain = KeysWetRouting::retirementGain(old, i);
        EXPECT_NEAR(detected[2 * i], full[2 * i] * gain, 1e-8);
        energy += std::abs(detected[2 * i]);
    }
    EXPECT_GT(energy, 0.001);
}

TEST(KeysTailRendererTest, WetPitchMatchesAcceptedKernelAtBothRates) {
    for (const int rate : {44100, 48000}) {
        SCOPED_TRACE(rate);
        const int start = rate / 4;
        const int size = rate / 4;
        const auto timeline = pitchTimeline(48000, 48000, 30);
        ASSERT_TRUE(timeline.valid());
        std::vector<float> send(2 * size);
        for (int i = 0; i < size; ++i)
            send[2 * i] = send[2 * i + 1] =
                0.25f * static_cast<float>(std::sin(2 * std::numbers::pi * 1000 * i / rate));
        auto r = request(send, start + size, rate);
        r.identity.startSample = start;
        r.identity.modulationRevision = 7;
        r.modulation = &timeline;
        r.initial.tailEnabled = true;
        r.initial.tail.returnLevelDb = 0;
        const auto shifted = readAll(KeysTailRenderer::render(r));
        r.initial.tail.followAmount01 = 0;
        const auto neutral = readAll(KeysTailRenderer::render(r));
        ASSERT_EQ(shifted.size(), send.size());
        ASSERT_EQ(neutral.size(), send.size());
        std::vector<float> l(size), right(size), targetL(size), targetR(size);
        for (int i = 0; i < size; ++i) {
            l[i] = neutral[2 * i];
            right[i] = neutral[2 * i + 1];
        }
        KeysTailControl cursor;
        ASSERT_TRUE(cursor.prepare({}, rate, &timeline, 7));
        ASSERT_TRUE(cursor.advanceTo(start));
        ASSERT_EQ(PitchShiftKernel::render({l, right, targetL, targetR},
                                           {&cursor,
                                            [](void *p, std::int64_t) noexcept {
                                                return static_cast<KeysTailControl *>(p)->tick();
                                            }}),
                  PitchRenderStatus::Complete);
        double delta = 0;
        for (int i = 0; i < size; ++i) {
            EXPECT_FLOAT_EQ(shifted[2 * i], targetL[i]);
            EXPECT_FLOAT_EQ(shifted[2 * i + 1], targetR[i]);
            delta += std::abs(shifted[2 * i] - neutral[2 * i]);
        }
        EXPECT_GT(delta, 1.0);
    }
}

TEST(KeysTailRendererTest, RejectsBudgetInvalidSchedulesAndStaleInputs) {
    const std::array impulse{1.0f, 1.0f};
    auto r = request(impulse, std::int64_t{1} << 24);
    EXPECT_EQ(KeysTailRenderer::render(r).status, Status::Failed);
    r.identity.endSample = std::int64_t{1} << 23;
    r.identity.modulationRevision = 7;
    const auto t = pitchTimeline(8192, 8192);
    r.modulation = &t;
    r.initial.tailEnabled = true;
    EXPECT_EQ(KeysTailRenderer::render(r).status, Status::Failed);
    r.identity.endSample = 8000;
    r.identity.modulationRevision = 8;
    EXPECT_EQ(KeysTailRenderer::render(r).status, Status::Stale);
    r.modulation = nullptr;
    EXPECT_EQ(KeysTailRenderer::render(r).status, Status::Missing);
    r.identity.modulationRevision = 0;
    const std::array overload{
        KeysWetChange{1, r.initial},
        KeysWetChange{2, r.initial},
        KeysWetChange{3, r.initial},
        KeysWetChange{4, r.initial},
    };
    r.changes = overload;
    const auto rejected = KeysTailRenderer::render(r);
    EXPECT_EQ(rejected.status, Status::Failed);
    EXPECT_FALSE(rejected.timeline);
}

TEST(KeysTailRendererTest, CancellationDoesNotPublishAndRetryIsDeterministic) {
    const std::array impulse{1.0f, 1.0f};
    auto r = request(impulse, 12000);
    std::atomic_bool stop{true};
    const auto cancelled = KeysTailRenderer::render(r, {&stop});
    EXPECT_EQ(cancelled.status, Status::Cancelled);
    EXPECT_FALSE(cancelled.timeline);
    stop.store(false);
    auto first = readAll(KeysTailRenderer::render(r, {&stop}));
    auto second = readAll(KeysTailRenderer::render(r));
    EXPECT_EQ(first, second);
}

TEST(RenderedWetTimelineTest, IdentityRangeAndConcurrentReaders) {
    const std::array impulse{1.0f, 1.0f};
    auto r = request(impulse, 16000);
    r.identity.startSample = 100;
    const auto result = KeysTailRenderer::render(r);
    ASSERT_TRUE(result.timeline);
    const auto pcm = readAll(result);
    const RenderedWetReader reader(result.timeline.get());
    std::array<float, 8> out;
    out.fill(42);
    EXPECT_EQ(reader.read(r.identity, 98, out), Status::Ready);
    EXPECT_TRUE(std::all_of(out.begin(), out.begin() + 4, [](float x) { return x == 0; }));
    EXPECT_TRUE(std::equal(out.begin() + 4, out.end(), pcm.begin()));
    auto stale = r.identity;
    ++stale.settingsRevision;
    out.fill(42);
    EXPECT_EQ(reader.read(stale, 5000, out), Status::Stale);
    EXPECT_EQ(out, (std::array<float, 8>{}));
    EXPECT_EQ(reader.read(r.identity, std::numeric_limits<std::int64_t>::max(), out),
              Status::Missing);
    std::vector<float> oversized(2 * 4097, 42);
    EXPECT_EQ(reader.read(r.identity, 100, oversized), Status::Failed);
    EXPECT_EQ(oversized.front(), 42);
    const auto read = [&] {
        std::array<float, 4096 * 2> samples{};
        for (int i = 0; i < 100; ++i) {
            EXPECT_EQ(reader.read(r.identity, 5000, samples), Status::Ready);
            EXPECT_TRUE(std::equal(samples.begin(), samples.end(), pcm.begin() + 9800));
        }
    };
    std::jthread other(read);
    read();
}

struct StreamStore {
    std::int64_t start = 0;
    std::span<const float> send, duck;
    std::vector<float> pcm;
    std::int64_t failAccumulateAt = -1;

    static void copy(std::span<const float> src, std::int64_t offset, std::span<float> out) {
        for (std::size_t i = 0; i < out.size(); ++i) {
            const auto at = static_cast<std::size_t>(2 * offset) + i;
            out[i] = at < src.size() ? src[at] : 0.0f;
        }
    }
    static bool readSend(void *context, std::int64_t sample, std::span<float> out) {
        auto &s = *static_cast<StreamStore *>(context);
        copy(s.send, sample - s.start, out);
        return sample >= s.start;
    }
    static bool readDuck(void *context, std::int64_t sample, std::span<float> out) {
        auto &s = *static_cast<StreamStore *>(context);
        copy(s.duck, sample - s.start, out);
        return sample >= s.start;
    }
    static bool accumulate(void *context, std::int64_t sample, std::span<const float> in) {
        auto &s = *static_cast<StreamStore *>(context);
        const auto offset = 2 * (sample - s.start);
        if (sample == s.failAccumulateAt || offset < 0 ||
            static_cast<std::size_t>(offset) + in.size() > s.pcm.size())
            return false;
        for (std::size_t i = 0; i < in.size(); ++i) {
            auto &value = s.pcm[static_cast<std::size_t>(offset) + i];
            value += in[i];
            if (!std::isfinite(value))
                return false;
        }
        return true;
    }
};

KeysWetStreamRequest streamRequest(const KeysWetRenderRequest &r, StreamStore &store) {
    store.start = r.identity.startSample;
    store.send = r.keysSend;
    store.duck = r.duckKey;
    store.pcm.assign(2 * (r.identity.endSample - r.identity.startSample), 0.0f);
    return {r.identity,
            r.modulation,
            r.harmonic,
            r.initial,
            r.changes,
            &store,
            StreamStore::readSend,
            r.identity.duckKeyRevision ? StreamStore::readDuck : nullptr,
            StreamStore::accumulate};
}

TEST(KeysTailContinuousTest, MatchesLegacyRenderAcrossPartitions) {
    constexpr int start = 2400;
    constexpr int frames = 30000;
    const auto timeline = pitchTimeline(start + frames, 21000, 30);
    ASSERT_TRUE(timeline.valid());
    std::vector<float> send(2 * 12000), duck(2 * frames);
    for (std::size_t i = 0; i < send.size() / 2; ++i) {
        send[2 * i] = 0.3f * static_cast<float>(std::sin(2 * std::numbers::pi * 700 * i / 48000));
        send[2 * i + 1] = -0.5f * send[2 * i];
    }
    send[2 * 5000] = 1.0f;
    for (std::size_t i = 0; i < duck.size(); ++i)
        duck[i] = i > 16000 && i < 30000 ? 0.6f : 0.0f;

    for (const bool smart : {false, true}) {
        SCOPED_TRACE(smart);
        auto r = request(send, start + frames);
        r.identity.startSample = start;
        r.identity.modulationRevision = 7;
        r.modulation = &timeline;
        r.initial.tailEnabled = true;
        if (smart) {
            r.initial.reverb.enabled = true;
            r.initial.reverb.reverb.enabled = true;
            r.initial.reverb.duckingEnabled = true;
            r.identity.duckKeyRevision = 3;
            r.duckKey = duck;
        }
        auto second = r.initial;
        second.tail.returnLevelDb = -3;
        auto third = second;
        third.tailEnabled = false;
        // The last two generations share a tail config, reusing the replay cursor.
        const std::array changes{
            KeysWetChange{start + 4000, second}, KeysWetChange{start + 6500, third},
            KeysWetChange{start + 9000, r.initial}, KeysWetChange{start + 15000, r.initial}};
        r.changes = changes;
        const auto expected = readAll(KeysTailRenderer::render(r));
        ASSERT_EQ(expected.size(), 2 * static_cast<std::size_t>(frames));
        for (const std::size_t partition : {4096u, 1u, 777u}) {
            SCOPED_TRACE(partition);
            StreamStore store;
            const auto stream = streamRequest(r, store);
            ASSERT_EQ(KeysTailRenderer::renderContinuous(stream, partition), Status::Ready);
            double maxError = 0;
            for (std::size_t i = 0; i < expected.size(); ++i)
                maxError = std::max(maxError, std::abs(double{expected[i]} - store.pcm[i]));
            EXPECT_LE(maxError, 2e-6);
            EXPECT_EQ(store.pcm, expected); // Same summation order: bit-identical.
        }
    }
}

TEST(KeysTailContinuousTest, MoreThanFourAudibleGenerationsMatchIndependentSum) {
    constexpr int frames = 16000;
    constexpr std::int64_t release = 5760;
    std::vector<float> send(2 * frames);
    for (int i = 0; i < frames; i += 450)
        send[2 * i] = send[2 * i + 1] = 0.5f;
    auto r = request(send, frames);
    const std::array<std::int64_t, 6> boundaries{600, 1200, 1800, 2400, 3000, 3600};
    std::vector<KeysWetChange> changes;
    for (const auto boundary : boundaries)
        changes.push_back({boundary, r.initial});
    r.changes = changes;
    EXPECT_EQ(KeysTailRenderer::render(r).status, Status::Failed); // Legacy capacity.

    StreamStore store;
    ASSERT_EQ(KeysTailRenderer::renderContinuous(streamRequest(r, store)), Status::Ready);

    // Oracle: each generation alone, from a fresh reverb, gated by its retirement gain.
    std::vector<float> expected(2 * frames);
    std::int64_t begin = 0;
    for (std::size_t g = 0; g <= boundaries.size(); ++g) {
        const bool last = g == boundaries.size();
        const auto retire = last ? std::int64_t{frames} : boundaries[g];
        const KeysWetRouting::Generation generation{r.initial, begin, retire, last ? 0 : release};
        std::vector<float> isolated(2 * frames);
        std::copy(send.begin() + 2 * begin, send.begin() + 2 * retire,
                  isolated.begin() + 2 * begin);
        const auto alone = readAll(KeysTailRenderer::render(request(isolated, frames)));
        ASSERT_EQ(alone.size(), expected.size());
        const auto end = std::min<std::int64_t>(frames, retire + generation.releaseFrames);
        for (auto n = begin; n < end; ++n) {
            const auto gain = KeysWetRouting::retirementGain(generation, n);
            for (int c = 0; c < 2; ++c)
                expected[2 * n + c] += static_cast<float>(alone[2 * n + c] * gain);
        }
        begin = retire;
    }
    double maxError = 0;
    for (std::size_t i = 0; i < expected.size(); ++i)
        maxError = std::max(maxError, std::abs(double{expected[i]} - store.pcm[i]));
    EXPECT_LE(maxError, 2e-6);
    // Six retiring tails and the active generation are audible at the last boundary.
    int retiring = 0;
    for (const auto boundary : boundaries)
        retiring += KeysWetRouting::retirementGain({r.initial, 0, boundary, release}, 3601) > 0;
    EXPECT_EQ(retiring, 6);
    EXPECT_GT(KeysWetRouting::retirementGain({r.initial, boundaries.back(), frames, 0}, 3601), 0);
}

TEST(KeysTailContinuousTest, RejectsInvalidRequestsAndNeverReportsPartialReady) {
    const std::array impulse{1.0f, 1.0f};
    auto r = request(impulse, 12000);
    StreamStore store;
    auto stream = streamRequest(r, store);
    EXPECT_EQ(KeysTailRenderer::renderContinuous(stream, 0), Status::Failed);
    EXPECT_EQ(KeysTailRenderer::renderContinuous(stream, 4097), Status::Failed);
    auto noSend = stream;
    noSend.readSend = nullptr;
    EXPECT_EQ(KeysTailRenderer::renderContinuous(noSend), Status::Missing);
    auto unexpectedDuck = stream;
    unexpectedDuck.readDuckKey = StreamStore::readDuck;
    EXPECT_EQ(KeysTailRenderer::renderContinuous(unexpectedDuck), Status::Stale);
    auto noSink = stream;
    noSink.accumulate = nullptr;
    EXPECT_EQ(KeysTailRenderer::renderContinuous(noSink), Status::Failed);
    auto stale = stream;
    const auto t = pitchTimeline(12000, 12000);
    stale.identity.modulationRevision = 8;
    stale.modulation = &t;
    EXPECT_EQ(KeysTailRenderer::renderContinuous(stale), Status::Stale);
    EXPECT_TRUE(std::all_of(store.pcm.begin(), store.pcm.end(), [](float x) { return x == 0; }));

    std::atomic_bool stop{true};
    EXPECT_EQ(KeysTailRenderer::renderContinuous(stream, 4096, {&stop}), Status::Cancelled);
    store.failAccumulateAt = 4096;
    stop.store(false);
    EXPECT_EQ(KeysTailRenderer::renderContinuous(stream, 4096, {&stop}), Status::Failed);
    store.failAccumulateAt = -1;
    std::fill(store.pcm.begin(), store.pcm.end(), 0.0f);
    ASSERT_EQ(KeysTailRenderer::renderContinuous(stream), Status::Ready);
    EXPECT_EQ(store.pcm, readAll(KeysTailRenderer::render(r)));
}

} // namespace
