#include "dsp/m5/GhostHarmony.h"
#include "dsp/m5/HarmonicContextTimeline.h"
#include "dsp/m5/SympatheticResonator.h"

#include "support/HarmonicReturnsReference.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <new>
#include <vector>

namespace {

struct Counts {
    std::size_t allocations = 0;
    std::size_t frees = 0;
};

thread_local Counts *measured = nullptr;

class AllocationScope {
  public:
    explicit AllocationScope(Counts &counts) noexcept { measured = &counts; }
    ~AllocationScope() { measured = nullptr; }
    AllocationScope(const AllocationScope &) = delete;
    AllocationScope &operator=(const AllocationScope &) = delete;
};

void *allocation(void *pointer) noexcept {
    if (measured && pointer) {
        ++measured->allocations;
    }
    return pointer;
}

void deallocation(bool occurred) noexcept {
    if (measured && occurred) {
        ++measured->frees;
    }
}

} // namespace

// Linked references from the host test executable and static DSP library.
// Library-internal calls and direct system allocators are outside --wrap.
extern "C" {
void *__real_malloc(std::size_t);
void *__real_calloc(std::size_t, std::size_t);
void *__real_realloc(void *, std::size_t);
void *__real_aligned_alloc(std::size_t, std::size_t);
int __real_posix_memalign(void **, std::size_t, std::size_t);
void __real_free(void *);

void *__wrap_malloc(std::size_t n) { return allocation(__real_malloc(n)); }
void *__wrap_calloc(std::size_t n, std::size_t size) { return allocation(__real_calloc(n, size)); }
void *__wrap_realloc(void *p, std::size_t n) {
    const bool existing = p != nullptr;
    void *result = __real_realloc(p, n);
    deallocation(existing && (result || n == 0));
    return allocation(result);
}
void *__wrap_aligned_alloc(std::size_t alignment, std::size_t size) {
    return allocation(__real_aligned_alloc(alignment, size));
}
int __wrap_posix_memalign(void **p, std::size_t alignment, std::size_t size) {
    const int result = __real_posix_memalign(p, alignment, size);
    if (result == 0) {
        allocation(*p);
    }
    return result;
}
void __wrap_free(void *p) {
    deallocation(p != nullptr);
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

void *allocateCpp(std::size_t n) noexcept { return __wrap_malloc(n == 0 ? 1 : n); }

void *alignedCpp(std::size_t n, std::align_val_t a) noexcept {
    void *result = nullptr;
    return __wrap_posix_memalign(&result, static_cast<std::size_t>(a), n == 0 ? 1 : n) == 0
               ? result
               : nullptr;
}

} // namespace

void *operator new(std::size_t n) { return require(allocateCpp(n)); }
void *operator new[](std::size_t n) { return require(allocateCpp(n)); }
void *operator new(std::size_t n, const std::nothrow_t &) noexcept { return allocateCpp(n); }
void *operator new[](std::size_t n, const std::nothrow_t &) noexcept { return allocateCpp(n); }
void *operator new(std::size_t n, std::align_val_t a) { return require(alignedCpp(n, a)); }
void *operator new[](std::size_t n, std::align_val_t a) { return require(alignedCpp(n, a)); }
void *operator new(std::size_t n, std::align_val_t a, const std::nothrow_t &) noexcept {
    return alignedCpp(n, a);
}
void *operator new[](std::size_t n, std::align_val_t a, const std::nothrow_t &) noexcept {
    return alignedCpp(n, a);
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
namespace ref = harmonic_reference;
constexpr int kLength = 88064;
constexpr std::uint64_t kRevision = 21;

TEST(M5HarmonicReturnsRtSafety, CountersRejectCalibratedAllocationAndFree) {
    auto *prior = ::operator new(17);
    void *(*volatile mallocCall)(std::size_t) = &std::malloc;
    void *(*volatile callocCall)(std::size_t, std::size_t) = &std::calloc;
    void *(*volatile reallocCall)(void *, std::size_t) = &std::realloc;
    void *(*volatile alignedCall)(std::size_t, std::size_t) = &std::aligned_alloc;
    int (*volatile posixCall)(void **, std::size_t, std::size_t) = &::posix_memalign;
    void (*volatile freeCall)(void *) = &std::free;
    Counts counts;
    int posix = -1;
    {
        AllocationScope scope(counts);
        auto *a = ::operator new(23);
        auto *b = ::operator new[](41);
        auto *c = ::operator new(65, std::align_val_t{64});
        auto *d = ::operator new[](65, std::align_val_t{64}, std::nothrow);
        auto *e = mallocCall(7);
        auto *f = callocCall(3, 7);
        auto *g = reallocCall(e, 333);
        auto *h = alignedCall(64, 128);
        void *j = nullptr;
        posix = posixCall(&j, 64, 49);
        ::operator delete(a, 23);
        ::operator delete[](b);
        ::operator delete(c, 65, std::align_val_t{64});
        ::operator delete[](d, std::align_val_t{64}, std::nothrow);
        ::operator delete(prior);
        freeCall(f);
        freeCall(g);
        freeCall(h);
        freeCall(j);
    }
    ASSERT_EQ(posix, 0);
    EXPECT_EQ(counts.allocations, 9u);
    EXPECT_EQ(counts.frees, 10u);
}

HarmonicContextTimeline makeTimeline() {
    constexpr HarmonicContextTimeline::Config config{0, kLength, kRevision};
    std::vector<HarmonicContextFrame> frames(*HarmonicContextTimeline::frameCountFor(config));
    for (std::size_t i = 0; i < frames.size(); ++i) {
        auto &frame = frames[i];
        const auto t = 8192 + 512 * static_cast<std::int64_t>(i);
        const int bank = t < 24576 ? 45 : t < 25088 ? 57 : t < 49152 ? 69 : 45;
        frame.frameIndex = t;
        frame.revision = kRevision;
        frame.validFlags = HarmonicContextFrame::ValidActiveNotes | HarmonicContextFrame::ValidBass;
        frame.activeNoteCount = 8;
        frame.bassMidiNote = t >= 28672 && t < 40960 ? 49 : 48;
        for (int note = 0; note < 8; ++note) {
            frame.activeNotes[note] = {bank + note, 1, t, std::min<std::int64_t>(t + 512, kLength)};
        }
    }
    return *HarmonicContextTimeline::create(config, std::move(frames));
}

ModulationFrame vocal(std::int64_t sample, std::uint64_t revision) {
    ModulationFrame frame{};
    frame.frameIndex = sample;
    frame.revision = revision;
    frame.validFlags = ModulationFrame::ValidPitch | ModulationFrame::ValidEnvelope;
    frame.voiced = true;
    frame.midiNote = 60;
    frame.freqHz = 261.62555f;
    frame.pitchConfidence = .8f;
    frame.vocalEnvelope = .75f;
    return frame;
}

struct Digest {
    std::uint64_t value = 14695981039346656037ull;
    void add(std::uint64_t k) { value = (value ^ k) * 1099511628211ull; }
    void number(double x) { add(std::bit_cast<std::uint64_t>(x)); }
};

std::uint64_t state(const SympatheticResonator &resonator, const GhostHarmony &ghost) {
    Digest digest;
    const auto modal = resonator.diagnostics();
    for (const auto &voices : {modal.active, modal.retiring}) {
        for (const auto &voice : voices) {
            digest.add(static_cast<std::uint64_t>(voice.midi));
            digest.add(voice.feeding);
            digest.number(voice.weight);
            digest.number(voice.target);
        }
    }
    digest.number(modal.bypass);
    for (const auto &osc : ghost.diagnostics()) {
        digest.add(static_cast<std::uint64_t>(osc.midi));
        digest.number(osc.phase);
        digest.number(osc.amplitude);
    }
    return digest.value;
}

struct Render {
    std::vector<float> resL = std::vector<float>(kLength);
    std::vector<float> resR = std::vector<float>(kLength);
    std::vector<float> ghostL = std::vector<float>(kLength);
    std::vector<float> ghostR = std::vector<float>(kLength);
    std::vector<std::uint64_t> probes = std::vector<std::uint64_t>(kLength);
    std::vector<int> harmony = std::vector<int>(kLength);
    Counts allocation;
    int maxActive = 0;
    int maxRetiring = 0;
    int maxOscillators = 0;
};

Render scheduledRender(const HarmonicContextTimeline &timeline, const std::vector<float> &dry,
                       std::span<const int> partition) {
    SympatheticResonator resonator;
    GhostHarmonySelector selector;
    GhostHarmony ghost;
    EXPECT_TRUE(resonator.prepare({.q = 300, .enabled = true}));
    EXPECT_TRUE(selector.prepare({.justIntonation = true}));
    EXPECT_TRUE(ghost.prepare({.levelDb = -24, .enabled = true}));
    Render out;
    std::array<GhostCommand, 4096> commands{};
    std::size_t callback = 0;
    int start = 0;
    {
        AllocationScope scope(out.allocation);
        for (int boundary = 0; boundary < kLength; ++callback) {
            boundary = std::min(kLength, boundary + partition[callback % partition.size()]);
            while (start < boundary) {
                if (start % 512 == 0) {
                    const auto revision =
                        start < 57344 || start >= 61440 ? kRevision : kRevision + 1;
                    if (start == 49152) {
                        resonator.reset();
                        selector.reset();
                        ghost.reset();
                    }
                    const bool enabled = (start / 4096) % 4 != 3;
                    resonator.setEnabled(enabled);
                    ghost.setEnabled(enabled);
                    resonator.setRevision(revision);
                    selector.setRevision(revision);
                    ghost.setRevision(revision);
                    const auto &context = timeline.read(start, revision);
                    resonator.updateContext(context, start);
                    selector.updateContext(context, start, start + 512);
                    selector.updateVocal(vocal(start, revision), start, 512,
                                         {revision, 60, 12, true});
                }
                const int end = std::min(boundary, (start / 512 + 1) * 512);
                const auto count = end - start;
                for (int i = 0; i < count; ++i) {
                    commands[i] = selector.tick(start + i);
                    out.harmony[start + i] = commands[i].candidate.midi;
                }
                resonator.process(dry.data() + start, dry.data() + start, out.resL.data() + start,
                                  out.resR.data() + start, count);
                ghost.process(commands.data(), out.ghostL.data() + start, out.ghostR.data() + start,
                              count);
                out.probes[end - 1] = state(resonator, ghost);
                const auto modal = resonator.diagnostics();
                int active = 0;
                int retiring = 0;
                for (std::size_t i = 0; i < modal.active.size(); ++i) {
                    active += modal.active[i].midi >= 0;
                    retiring += modal.retiring[i].midi >= 0;
                }
                const auto oscillators = ghost.diagnostics();
                out.maxActive = std::max(out.maxActive, active);
                out.maxRetiring = std::max(out.maxRetiring, retiring);
                out.maxOscillators =
                    std::max(out.maxOscillators,
                             int(oscillators[0].midi >= 0) + int(oscillators[1].midi >= 0));
                start = end;
            }
        }
    }
    return out;
}

TEST(M5HarmonicReturnsRtSafety, CombinedScheduleIsBitwiseInvariantAndAllocationFree) {
    const auto timeline = makeTimeline();
    std::vector<float> dry(kLength);
    for (std::size_t i = 0; i < dry.size(); ++i) {
        dry[i] = static_cast<float>(.2 * std::sin(2 * ref::pi * 220 * i / 48000) +
                                    .1 * std::sin(2 * ref::pi * 440 * i / 48000));
    }
    const auto untouched = dry;
    constexpr int one[]{1};
    const auto oracle = scheduledRender(timeline, dry, one);
    EXPECT_EQ(oracle.maxActive, 8);
    EXPECT_EQ(oracle.maxRetiring, 8);
    EXPECT_EQ(oracle.maxOscillators, 2);
    EXPECT_EQ(oracle.harmony[15391], -1);
    EXPECT_EQ(oracle.harmony[15392], 63);
    EXPECT_EQ(oracle.harmony[57344], -1);
    EXPECT_EQ(oracle.resL, oracle.resR);
    EXPECT_EQ(oracle.ghostL, oracle.ghostR);
    EXPECT_EQ(oracle.allocation.allocations, 0u);
    EXPECT_EQ(oracle.allocation.frees, 0u);
    const std::vector<std::vector<int>> schedules{
        {64}, {128}, {256}, {511}, {512}, {1024}, {4096}, {17, 509, 2, 1021, 64, 4093}, {1}};
    for (const auto &schedule : schedules) {
        const auto actual = scheduledRender(timeline, dry, schedule);
        EXPECT_EQ(actual.allocation.allocations, 0u);
        EXPECT_EQ(actual.allocation.frees, 0u);
        EXPECT_EQ(actual.harmony, oracle.harmony);
        for (int n = 0; n < kLength; ++n) {
            ASSERT_EQ(std::bit_cast<std::uint32_t>(actual.resL[n]),
                      std::bit_cast<std::uint32_t>(oracle.resL[n]))
                << n;
            ASSERT_EQ(std::bit_cast<std::uint32_t>(actual.resR[n]),
                      std::bit_cast<std::uint32_t>(oracle.resR[n]))
                << n;
            ASSERT_EQ(std::bit_cast<std::uint32_t>(actual.ghostL[n]),
                      std::bit_cast<std::uint32_t>(oracle.ghostL[n]))
                << n;
            ASSERT_EQ(std::bit_cast<std::uint32_t>(actual.ghostR[n]),
                      std::bit_cast<std::uint32_t>(oracle.ghostR[n]))
                << n;
            if (actual.probes[n] != 0) {
                ASSERT_EQ(actual.probes[n], oracle.probes[n]) << n;
            }
        }
    }
    EXPECT_EQ(dry, untouched);
}

TEST(M5HarmonicReturnsRtSafety, LongBlocksMatchSingleSamplesAndColdPathsAreCovered) {
    constexpr std::size_t frames = 4096;
    SympatheticResonator modal;
    GhostHarmony synth;
    const auto timeline = makeTimeline();
    std::array<float, frames> input{}, l{}, r{}, serial{}, ghostL{}, ghostR{}, one{};
    std::array<GhostCommand, frames> commands{};
    input[0] = .5f;
    commands.fill({{72, 3, 32}, kRevision, 12, 1});
    Counts counts;
    {
        AllocationScope scope(counts);
        modal.reset();
        synth.reset();
        modal.setRevision(kRevision);
        synth.setRevision(kRevision);
        modal.process(input.data(), input.data(), l.data(), r.data(), frames);
        synth.process(commands.data(), ghostL.data(), ghostR.data(), frames);
    }
    EXPECT_EQ(counts.allocations, 0u);
    EXPECT_EQ(counts.frees, 0u);
    EXPECT_EQ(l, r);
    EXPECT_EQ(ghostL, ghostR);
    ASSERT_TRUE(modal.prepare({.enabled = true}));
    ASSERT_TRUE(synth.prepare({.enabled = true}));
    auto context = timeline.read(8192, kRevision);
    for (auto &note : context.activeNotes) {
        note.endSample = 8192 + frames;
    }
    {
        AllocationScope scope(counts);
        modal.updateContext(context, 8192);
        modal.process(input.data(), input.data(), l.data(), r.data(), frames);
        synth.process(commands.data(), ghostL.data(), ghostR.data(), frames);
        modal.reset();
        synth.reset();
        modal.updateContext(context, 8192);
        for (std::size_t k = 0; k < frames; ++k) {
            modal.process(&input[k], &input[k], &serial[k], &r[k], 1);
            one[k] = synth.tick(commands[k]);
        }
    }
    EXPECT_EQ(counts.allocations, 0u);
    EXPECT_EQ(counts.frees, 0u);
    EXPECT_EQ(l, serial);
    EXPECT_EQ(ghostL, one);
    EXPECT_GT(*std::max_element(serial.begin(), serial.end()), 0);
    EXPECT_GT(*std::max_element(one.begin(), one.end()), .001f);
}

} // namespace
