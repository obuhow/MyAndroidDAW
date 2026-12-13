#include "dsp/SignalPath.h"
#include "dsp/m5/BreathGroove.h"
#include "dsp/m5/Glue.h"
#include "dsp/m5/MicroDetune.h"
#include "dsp/m5/Tremolo.h"
#include "support/BreathGlueReference.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdlib>
#include <new>

namespace {

struct ConstantPreparedPcm {
    float value = 0.0F;
    unsigned reads = 0;
};

dsp::m5::M5PcmStatus readConstantPreparedPcm(void *context, std::int64_t,
                                             std::span<float> output) noexcept {
    auto *source = static_cast<ConstantPreparedPcm *>(context);
    if (source == nullptr)
        return dsp::m5::M5PcmStatus::Invalid;
    ++source->reads;
    std::fill(output.begin(), output.end(), source->value);
    return dsp::m5::M5PcmStatus::Ready;
}

struct Counts {
    unsigned allocations = 0, frees = 0;
};
thread_local Counts *measured = nullptr;

struct AllocationScope {
    explicit AllocationScope(Counts &counts) noexcept { measured = &counts; }
    ~AllocationScope() { measured = nullptr; }
    AllocationScope(const AllocationScope &) = delete;
    AllocationScope &operator=(const AllocationScope &) = delete;
};

void *recordAllocation(void *p) noexcept {
    if (measured && p) {
        ++measured->allocations;
    }
    return p;
}

void recordFree(bool freed) noexcept {
    if (measured && freed) {
        ++measured->frees;
    }
}

} // namespace

// Like the T4 executable, this measures linked C calls and interposed C++
// operators on the measured thread; calls internal to shared libraries and
// direct OS APIs are outside the linker wrappers.
extern "C" {
void *__real_malloc(std::size_t);
void *__real_calloc(std::size_t, std::size_t);
void *__real_realloc(void *, std::size_t);
void *__real_aligned_alloc(std::size_t, std::size_t);
int __real_posix_memalign(void **, std::size_t, std::size_t);
void __real_free(void *);

void *__wrap_malloc(std::size_t n) { return recordAllocation(__real_malloc(n)); }
void *__wrap_calloc(std::size_t n, std::size_t size) {
    return recordAllocation(__real_calloc(n, size));
}
void *__wrap_realloc(void *p, std::size_t n) {
    const bool hadAllocation = p != nullptr;
    void *result = __real_realloc(p, n);
    recordFree(hadAllocation && (result || n == 0));
    return recordAllocation(result);
}
void *__wrap_aligned_alloc(std::size_t alignment, std::size_t size) {
    return recordAllocation(__real_aligned_alloc(alignment, size));
}
int __wrap_posix_memalign(void **p, std::size_t alignment, std::size_t size) {
    const int result = __real_posix_memalign(p, alignment, size);
    if (result == 0) {
        recordAllocation(*p);
    }
    return result;
}
void __wrap_free(void *p) {
    recordFree(p != nullptr);
    __real_free(p);
}
}

namespace {
void *require(void *p) {
    if (!p) {
        throw std::bad_alloc{};
    }
    return p;
}
void *allocate(std::size_t n) noexcept { return __wrap_malloc(n ? n : 1); }
void *allocate(std::size_t n, std::align_val_t a) noexcept {
    void *p = nullptr;
    return __wrap_posix_memalign(&p, static_cast<std::size_t>(a), n ? n : 1) == 0 ? p : nullptr;
}
} // namespace

void *operator new(std::size_t n) { return require(allocate(n)); }
void *operator new[](std::size_t n) { return require(allocate(n)); }
void *operator new(std::size_t n, const std::nothrow_t &) noexcept { return allocate(n); }
void *operator new[](std::size_t n, const std::nothrow_t &) noexcept { return allocate(n); }
void *operator new(std::size_t n, std::align_val_t a) { return require(allocate(n, a)); }
void *operator new[](std::size_t n, std::align_val_t a) { return require(allocate(n, a)); }
void *operator new(std::size_t n, std::align_val_t a, const std::nothrow_t &) noexcept {
    return allocate(n, a);
}
void *operator new[](std::size_t n, std::align_val_t a, const std::nothrow_t &) noexcept {
    return allocate(n, a);
}
void operator delete(void *p) noexcept { __wrap_free(p); }
void operator delete[](void *p) noexcept { __wrap_free(p); }
void operator delete(void *p, std::size_t) noexcept { __wrap_free(p); }
void operator delete[](void *p, std::size_t) noexcept { __wrap_free(p); }
void operator delete(void *p, const std::nothrow_t &) noexcept { __wrap_free(p); }
void operator delete[](void *p, const std::nothrow_t &) noexcept { __wrap_free(p); }
void operator delete(void *p, std::align_val_t) noexcept { __wrap_free(p); }
void operator delete[](void *p, std::align_val_t) noexcept { __wrap_free(p); }
void operator delete(void *p, std::size_t, std::align_val_t) noexcept { __wrap_free(p); }
void operator delete[](void *p, std::size_t, std::align_val_t) noexcept { __wrap_free(p); }
void operator delete(void *p, std::align_val_t, const std::nothrow_t &) noexcept { __wrap_free(p); }
void operator delete[](void *p, std::align_val_t, const std::nothrow_t &) noexcept {
    __wrap_free(p);
}

namespace {
using namespace dsp::m5;
namespace ref = breath_glue_ref;

TEST(M5BreathGlueRtSafety, CalibratedCppAndCAllocationAndFree) {
    void *(*volatile m)(std::size_t) = &std::malloc;
    void *(*volatile c)(std::size_t, std::size_t) = &std::calloc;
    void *(*volatile r)(void *, std::size_t) = &std::realloc;
    void *(*volatile a)(std::size_t, std::size_t) = &std::aligned_alloc;
    int (*volatile aligned)(void **, std::size_t, std::size_t) = &::posix_memalign;
    void (*volatile f)(void *) = &std::free;
    auto *outside = m(17);
    Counts count;
    int status = -1;
    {
        AllocationScope guard(count);
        auto *malloced = m(17);
        auto *zeroed = c(4, 7);
        auto *resized = r(malloced, 108);
        auto *cAligned = a(64, 128);
        void *posix = nullptr;
        status = aligned(&posix, 64, 128);
        auto *scalar = ::operator new(55);
        auto *array = ::operator new[](128, std::align_val_t{64});
        ::operator delete(scalar, 55);
        ::operator delete[](array, std::align_val_t{64});
        f(outside);
        f(zeroed);
        f(resized);
        f(cAligned);
        f(posix);
    }
    ASSERT_EQ(status, 0);
    EXPECT_EQ(count.allocations, 7u);
    EXPECT_EQ(count.frees, 8u);
}

constexpr int rate = 48000;
constexpr int samples = 60 * rate;
constexpr int tail = 4096;

struct Event {
    int sample;
    std::uint32_t word;
};

std::uint32_t next(std::uint32_t &state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

struct Render {
    std::vector<std::array<float, 8>> pcm;
    std::vector<std::array<double, 18>> probes;
};

void schedule(const std::vector<Event> &events, std::span<const int> partition,
              std::span<const float> inputL, std::span<const float> inputR, Render &record,
              const Render *expected) {
    BreathGroove breath;
    Tremolo tremolo;
    MicroDetune detune;
    Glue glue;
    BreathGrooveConfig breathConfig{.enabled = true};
    TremoloConfig tremoloConfig{.enabled = true, .vibratoFollow = true};
    MicroDetuneConfig detuneConfig{.enabled = true};
    GlueConfig glueConfig{.enabled = true};
    ASSERT_TRUE(breath.prepare(breathConfig));
    ASSERT_TRUE(tremolo.prepare(tremoloConfig));
    ASSERT_TRUE(detune.prepare(detuneConfig));
    ASSERT_TRUE(glue.prepare(glueConfig));
    std::array<std::array<float, 4096>, 8> channels{};
    Counts count;
    int mismatch = -1;
    bool status = true;
    {
        AllocationScope guard(count);
        for (std::size_t segment = 0, callback = 0; segment < events.size(); ++segment) {
            const auto [start, word] = events[segment];
            auto f = ref::frame(static_cast<float>(word & 255) / 255);
            const auto revision = (word & 256) ? 9u : 7u;
            breath.setRevision(revision);
            tremolo.setRevision(revision);
            if (word & 512) {
                f.validFlags = 0;
            }
            f.validFlags |= word & 1024 ? f.ValidVibrato : 0;
            f.vibratoRateHz = word & 2048 ? 4 : 7;
            f.bpm = word & 4096 ? 30 : 260;
            breath.updateContext(f);
            tremolo.updateContext(f);
            breathConfig.enabled = !(word & 8192);
            breathConfig.bellowsPolarity = word & 16384;
            breathConfig.strength = word & 32768 ? 0 : 1;
            breathConfig.filterDepth = word & 65536 ? 1 : 0;
            breathConfig.attackMs = word & 131072 ? 10 : 20;
            breathConfig.releaseMs = word & 262144 ? 120 : 250;
            tremoloConfig.enabled = !(word & 524288);
            tremoloConfig.depth = word & 1048576 ? 1 : 0;
            tremoloConfig.rateHz = word & 2097152 ? 0 : 8;
            tremoloConfig.stereoPhaseDeg = word & 4194304 ? 180 : 90;
            detuneConfig.amplitudeMs = word & 8388608 ? .2 : 0;
            detuneConfig.rateHz = word & 16777216 ? .5 : 8;
            detuneConfig.stereoPhaseDeg = word & 33554432 ? 0 : 180;
            glueConfig.driveDb = word & 67108864 ? 12 : 0;
            glueConfig.bias = word & 134217728 ? .3 : 0;
            glueConfig.mix = word & 268435456 ? 1 : 0;
            status &= breath.setConfig(breathConfig);
            status &= tremolo.setConfig(tremoloConfig);
            status &= detune.setConfig(detuneConfig);
            status &= glue.setConfig(glueConfig);
            detune.setBypassed(word & 536870912);
            glue.setBypassed(word & 1073741824);
            const int end =
                segment + 1 < events.size() ? events[segment + 1].sample : samples + tail;
            for (int n = start; n < end; ++callback) {
                const int frames = std::min(end - n, partition[callback % partition.size()]);
                breath.process(inputL.data() + n, inputR.data() + n, channels[0].data(),
                               channels[1].data(), frames);
                tremolo.process(channels[0].data(), channels[1].data(), channels[2].data(),
                                channels[3].data(), frames);
                detune.process(channels[2].data(), channels[3].data(), channels[4].data(),
                               channels[5].data(), frames);
                glue.process(channels[4].data(), channels[5].data(), channels[6].data(),
                             channels[7].data(), frames);
                for (int i = 0; i < frames; ++i) {
                    for (std::size_t ch = 0; ch < channels.size(); ++ch) {
                        const float y = channels[ch][i];
                        if (!expected) {
                            record.pcm[n + i][ch] = y;
                        } else if (std::bit_cast<std::uint32_t>(expected->pcm[n + i][ch]) !=
                                   std::bit_cast<std::uint32_t>(y)) {
                            mismatch = n + i;
                        }
                        status &= std::isfinite(y);
                    }
                }
                n += frames;
            }
            const auto filter = breath.filterState();
            const auto dcL = glue.dcState(0), dcR = glue.dcState(1);
            const std::array<double, 18> probe{breath.envelope(),
                                               breath.gainDb(),
                                               breath.filterMix(),
                                               breath.bypassMix(),
                                               filter[0][0],
                                               filter[0][1],
                                               filter[1][0],
                                               filter[1][1],
                                               tremolo.phase(),
                                               tremolo.currentRateHz(),
                                               tremolo.depth(),
                                               detune.phase(),
                                               detune.delays()[0],
                                               detune.delays()[1],
                                               dcL[0],
                                               dcL[1],
                                               dcR[0],
                                               dcR[1]};
            if (expected) {
                status &= probe == expected->probes[segment];
            } else {
                record.probes[segment] = probe;
            }
        }
    }
    EXPECT_TRUE(status);
    EXPECT_EQ(mismatch, -1);
    EXPECT_EQ(count.allocations, 0u);
    EXPECT_EQ(count.frees, 0u);
}

TEST(M5BreathGlueRtSafety, SixtySecondScheduleBitwiseAcrossAllPartitions) {
    std::uint32_t random = 0x25da913c;
    std::vector<Event> events;
    for (int n = 0; n < samples; n += 1 + static_cast<int>(next(random) % 9001)) {
        events.push_back({n, next(random)});
        // Rapid reversal, including repeated requests within one 20 ms ramp.
        if (n % 4 == 0 && n + 1 < samples) {
            ++n;
            events.push_back({n, events.back().word ^ 0x60002000u});
        }
    }
    events.push_back({samples, 0});
    std::vector<float> left(samples + tail), right(left.size());
    for (int n = 0; n < samples; ++n) {
        const auto noise = next(random);
        left[n] = noise & 1 ? 1.f : -.99f;
        right[n] = static_cast<float>(static_cast<int>(noise % 2001) - 1000) * .0008f;
    }
    left[321] = std::numeric_limits<float>::max();
    right[322] = std::numeric_limits<float>::quiet_NaN();
    // The drain includes an asymmetric probe to distinguish hidden histories.
    left[samples + 23] = .3f;
    right[samples + 31] = -.4f;
    Render baseline{std::vector<std::array<float, 8>>(left.size()),
                    std::vector<std::array<double, 18>>(events.size())};
    constexpr int single[]{1};
    schedule(events, single, left, right, baseline, nullptr);
    for (int frames : {64, 128, 256, 511, 512, 1024, 4096}) {
        schedule(events, std::span(&frames, 1), left, right, baseline, &baseline);
    }
    constexpr int irregular[]{17, 4093, 3, 62, 1021, 1, 175};
    schedule(events, irregular, left, right, baseline, &baseline);
}

TEST(M5BreathGlueRtSafety, ColdResetStoppedAndSampleApisAreAllocationFree) {
    BreathGroove breath;
    Tremolo tremolo;
    MicroDetune detune;
    Glue glue;
    PolyphaseOversampler oversampler;
    GlueDcBlocker dc;
    ASSERT_TRUE(breath.prepare());
    ASSERT_TRUE(tremolo.prepare());
    ASSERT_TRUE(detune.prepare());
    ASSERT_TRUE(glue.prepare());
    oversampler.prepare();
    ASSERT_TRUE(dc.prepare(rate));
    float l = -1.25f, r = .5f;
    double y = 0;
    Counts count;
    {
        AllocationScope guard(count);
        breath.reset();
        tremolo.reset();
        detune.reset();
        glue.reset();
        oversampler.reset();
        dc.reset();
        tremolo.anchorProjectPhase(77777);
        breath.setEnabled(false);
        tremolo.setEnabled(false);
        breath.process(&l, &r, &l, &r, 1);
        tremolo.process(&l, &r, &l, &r, 1);
        detune.process(&l, &r, &l, &r, 1);
        glue.process(&l, &r, &l, &r, 1);
        y = dc.tick(oversampler.downsample(oversampler.upsample(l))) + glue.transfer(r);
    }
    EXPECT_EQ(l, -1.25f);
    EXPECT_EQ(r, .5f);
    EXPECT_TRUE(std::isfinite(y));
    EXPECT_EQ(count.allocations, 0u);
    EXPECT_EQ(count.frees, 0u);
}

TEST(M5BreathGlueRtSafety, ActiveSignalPathM5BlockProcessingIsAllocationFree) {
    constexpr std::size_t frames = 4096;
    ConstantPreparedPcm preparedBass{.value = 0.125F};
    dsp::m5::M5SignalPathConfig config{};
    config.enabled = true;
    config.sampleRate = rate;
    config.requireModulation = false;
    config.requireHarmonic = false;
    config.requireTunedBass = true;
    config.tunedBass = {.context = &preparedBass,
                        .read = readConstantPreparedPcm,
                        .identity = 1,
                        .expectedIdentity = 1,
                        .sampleRate = rate,
                        .startSample = 0,
                        .endSample = frames * 16};
    config.mirror.enabled = false;
    config.microDetune.enabled = true;
    config.glue.enabled = true;

    dsp::SignalPath path;
    path.prepare(rate);
    ASSERT_TRUE(path.configureM5(config));

    std::array<float, frames * 2> bass{};
    std::array<float, frames * 2> riff{};
    std::array<float, frames * 2> output{};
    bass.fill(0.25F);
    riff.fill(0.5F);
    std::array<dsp::SignalPathTrack, 2> tracks{};
    tracks[0].data = bass.data();
    tracks[0].numFrames = frames;
    tracks[0].trackIndex = 0;
    tracks[0].trackId = 1;
    tracks[0].role = dsp::TrackRole::Keys;
    tracks[0].m5KeysRole = dsp::M5KeysRole::Bass;
    tracks[1].data = riff.data();
    tracks[1].numFrames = frames;
    tracks[1].trackIndex = 1;
    tracks[1].trackId = 2;
    tracks[1].role = dsp::TrackRole::Keys;
    tracks[1].m5KeysRole = dsp::M5KeysRole::Riff;

    dsp::MasterLimiterParams limiter{};
    dsp::SmartReverbParams reverb{};
    reverb.masterReverb.enabled = true;
    tracks[1].reverbSend = 0.5F;
    path.process(tracks, output.data(), frames, 1.0F, limiter, reverb);

    Counts count;
    {
        AllocationScope guard(count);
        for (int block = 0; block < 8; ++block) {
            path.setM5BlockEnabled(block % 2 == 0);
            path.process(tracks, output.data(), frames, 1.0F, limiter, reverb);
        }
    }
    EXPECT_EQ(count.allocations, 0u);
    EXPECT_EQ(count.frees, 0u);
    EXPECT_EQ(preparedBass.reads, 5u);
    for (const float sample : output)
        EXPECT_TRUE(std::isfinite(sample));
}
} // namespace
