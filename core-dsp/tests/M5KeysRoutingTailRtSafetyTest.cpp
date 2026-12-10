#include "dsp/m5/KeysRoleRouting.h"
#include "dsp/m5/KeysTailRenderer.h"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstdlib>
#include <new>

namespace {
thread_local unsigned *calls = nullptr;
thread_local std::atomic_bool *cancelAtKernel = nullptr;

void countCall() noexcept {
    if (calls)
        ++*calls;
}

class Measure {
  public:
    explicit Measure(unsigned &count) noexcept { calls = &count; }
    ~Measure() { calls = nullptr; }
    Measure(const Measure &) = delete;
    Measure &operator=(const Measure &) = delete;
};
} // namespace

extern "C" {
void *__real_malloc(std::size_t);
void *__real_calloc(std::size_t, std::size_t);
void *__real_realloc(void *, std::size_t);
void *__real_aligned_alloc(std::size_t, std::size_t);
int __real_posix_memalign(void **, std::size_t, std::size_t);
void __real_free(void *);

void *__wrap_malloc(std::size_t size) {
    countCall();
    // T2's TimeMap allocates 8192 doubles after the generation's wet PCM is rendered.
    if (cancelAtKernel && size == 8192 * sizeof(double))
        cancelAtKernel->store(true, std::memory_order_relaxed);
    return __real_malloc(size);
}
void *__wrap_calloc(std::size_t count, std::size_t size) {
    countCall();
    return __real_calloc(count, size);
}
void *__wrap_realloc(void *p, std::size_t size) {
    countCall();
    return __real_realloc(p, size);
}
void *__wrap_aligned_alloc(std::size_t alignment, std::size_t size) {
    countCall();
    return __real_aligned_alloc(alignment, size);
}
int __wrap_posix_memalign(void **p, std::size_t alignment, std::size_t size) {
    countCall();
    return __real_posix_memalign(p, alignment, size);
}
void __wrap_free(void *p) {
    countCall();
    __real_free(p);
}
}

void *operator new(std::size_t size) {
    if (void *p = __wrap_malloc(size ? size : 1))
        return p;
    throw std::bad_alloc{};
}
void *operator new[](std::size_t size) { return ::operator new(size); }
void *operator new(std::size_t size, std::align_val_t alignment) {
    void *p = nullptr;
    if (__wrap_posix_memalign(&p, static_cast<std::size_t>(alignment), size ? size : 1) == 0)
        return p;
    throw std::bad_alloc{};
}
void *operator new[](std::size_t size, std::align_val_t alignment) {
    return ::operator new(size, alignment);
}
void *operator new(std::size_t size, const std::nothrow_t &) noexcept {
    return __wrap_malloc(size ? size : 1);
}
void *operator new[](std::size_t size, const std::nothrow_t &tag) noexcept {
    return ::operator new(size, tag);
}
void *operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t &) noexcept {
    void *p = nullptr;
    return __wrap_posix_memalign(&p, static_cast<std::size_t>(alignment), size ? size : 1) == 0
               ? p
               : nullptr;
}
void *operator new[](std::size_t size, std::align_val_t alignment,
                     const std::nothrow_t &tag) noexcept {
    return ::operator new(size, alignment, tag);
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

TEST(M5KeysRoutingTailRtSafety, WrappersDetectCppAndCAllocationsAndFrees) {
    unsigned count = 0;
    {
        const Measure measure(count);
        auto *a = __wrap_malloc(64);
        auto *b = ::operator new[](64, std::align_val_t{64});
        auto *c = ::operator new(64, std::nothrow);
        __wrap_free(a);
        ::operator delete[](b, std::align_val_t{64});
        ::operator delete(c);
    }
    EXPECT_EQ(count, 6u);
}

TEST(M5KeysRoutingTailRtSafety, RawPostInsertAndWetReadsAtMaximumBlockHaveNoAllocations) {
    constexpr auto frames = RenderedWetReader::kMaxReadFrames;
    std::array<float, frames * 2> source{}, bass{}, riff{}, unified{}, wet{};
    source[0] = source[1] = 1;
    KeysRoleRouting routing;
    ASSERT_TRUE(routing.prepare(frames));
    const std::array clips{KeysMixInput{source},
                           KeysMixInput{source, 0, 2, KeysClipRole::Bass, KeysMixSemantics::Raw}};
    KeysWetRenderRequest r{};
    r.identity = {.keysRevision = 1, .settingsRevision = 1, .endSample = frames};
    r.keysSend = source;
    r.initial.reverb.masterReverb.enabled = true;
    const auto rendered = KeysTailRenderer::render(r);
    ASSERT_TRUE(rendered.timeline);
    const RenderedWetReader reader(rendered.timeline.get());
    auto stale = r.identity;
    ++stale.keysRevision;
    unsigned count = 0;
    bool valid = true;
    {
        const Measure measure(count);
        for (int i = 0; i < 200; ++i) {
            valid &= routing.apply(clips, 0, {bass, riff, unified});
            valid &= reader.read(stale, 0, wet) == RenderedWetStatus::Stale;
            valid &= reader.read(r.identity, frames, wet) == RenderedWetStatus::Missing;
            valid &= reader.read(r.identity, -1, wet) == RenderedWetStatus::Ready;
        }
    }
    EXPECT_TRUE(valid);
    EXPECT_EQ(count, 0u);
    EXPECT_GT(unified[0], 1.0f);
}

TEST(M5KeysRoutingTailRtSafety, CancellationInsideAcceptedKernelPublishesNothing) {
    constexpr int frames = 16000;
    constexpr std::uint64_t revision = 42;
    std::vector<ModulationFrame> control;
    for (int sample = 2048; sample <= frames; sample += 512) {
        ModulationFrame frame{};
        frame.frameIndex = sample;
        frame.revision = revision;
        frame.voiced = true;
        frame.validFlags = ModulationFrame::ValidPitch;
        frame.freqHz = 446;
        frame.midiNote = 69;
        frame.pitchConfidence = 1;
        control.push_back(frame);
    }
    const auto modulation = ModulationTimeline::fromFrames(
        {.revision = revision, .sourceLength = frames}, std::move(control));
    ASSERT_TRUE(modulation.valid());
    const std::array source{1.0f, 1.0f};
    KeysWetRenderRequest r{};
    r.identity = {.keysRevision = 1,
                  .modulationRevision = revision,
                  .settingsRevision = 1,
                  .endSample = frames};
    r.keysSend = source;
    r.modulation = &modulation;
    r.initial.reverb.masterReverb.enabled = true;
    r.initial.tailEnabled = true;
    std::atomic_bool cancel{false};
    cancelAtKernel = &cancel;
    const auto cancelled = KeysTailRenderer::render(r, {&cancel});
    cancelAtKernel = nullptr;
    EXPECT_TRUE(cancel.load());
    EXPECT_EQ(cancelled.status, RenderedWetStatus::Cancelled);
    EXPECT_FALSE(cancelled.timeline);
    EXPECT_EQ(KeysTailRenderer::render(r).status, RenderedWetStatus::Ready);
}

} // namespace
