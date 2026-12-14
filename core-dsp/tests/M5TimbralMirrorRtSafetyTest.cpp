#include "dsp/m5/TimbralMirror.h"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <new>

namespace {
struct Counts {
    std::size_t allocations = 0;
    std::size_t frees = 0;
};

thread_local Counts *active = nullptr;

class AllocationScope {
  public:
    explicit AllocationScope(Counts &counts) noexcept { active = &counts; }
    ~AllocationScope() { active = nullptr; }
    AllocationScope(const AllocationScope &) = delete;
    AllocationScope &operator=(const AllocationScope &) = delete;
};

void *allocate(std::size_t size) noexcept {
    if (active)
        ++active->allocations;
    return std::malloc(size == 0 ? 1 : size);
}

void *allocateAligned(std::size_t size, std::align_val_t alignment) noexcept {
    if (active)
        ++active->allocations;
    const auto a = static_cast<std::size_t>(alignment);
    if (size > std::numeric_limits<std::size_t>::max() - a)
        return nullptr;
    return std::aligned_alloc(a, size == 0 ? a : (size + a - 1) / a * a);
}

void release(void *ptr) noexcept {
    if (ptr && active)
        ++active->frees;
    std::free(ptr);
}

void *require(void *ptr) {
    if (!ptr)
        throw std::bad_alloc();
    return ptr;
}
} // namespace

namespace dsp::test {
std::array<std::size_t, 2> measureCppAllocations(const std::function<void()> &action) {
    Counts counts;
    {
        const AllocationScope scope(counts);
        action();
    }
    return {counts.allocations, counts.frees};
}
} // namespace dsp::test

// Host-only interposition for global C++ allocation. Direct C allocation or
// allocations inside non-interposed libraries require separate source review.
void *operator new(std::size_t size) { return require(allocate(size)); }
void *operator new[](std::size_t size) { return require(allocate(size)); }
void *operator new(std::size_t size, const std::nothrow_t &) noexcept { return allocate(size); }
void *operator new[](std::size_t size, const std::nothrow_t &) noexcept { return allocate(size); }
void *operator new(std::size_t size, std::align_val_t align) {
    return require(allocateAligned(size, align));
}
void *operator new[](std::size_t size, std::align_val_t align) {
    return require(allocateAligned(size, align));
}
void *operator new(std::size_t size, std::align_val_t align, const std::nothrow_t &) noexcept {
    return allocateAligned(size, align);
}
void *operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t &) noexcept {
    return allocateAligned(size, align);
}
void operator delete(void *p) noexcept { release(p); }
void operator delete[](void *p) noexcept { release(p); }
void operator delete(void *p, std::size_t) noexcept { release(p); }
void operator delete[](void *p, std::size_t) noexcept { release(p); }
void operator delete(void *p, const std::nothrow_t &) noexcept { release(p); }
void operator delete[](void *p, const std::nothrow_t &) noexcept { release(p); }
void operator delete(void *p, std::align_val_t) noexcept { release(p); }
void operator delete[](void *p, std::align_val_t) noexcept { release(p); }
void operator delete(void *p, std::size_t, std::align_val_t) noexcept { release(p); }
void operator delete[](void *p, std::size_t, std::align_val_t) noexcept { release(p); }
void operator delete(void *p, std::align_val_t, const std::nothrow_t &) noexcept { release(p); }
void operator delete[](void *p, std::align_val_t, const std::nothrow_t &) noexcept { release(p); }

namespace {
using namespace dsp::m5;

TEST(M5TimbralMirrorRtSafetyTest, CounterDetectsScalarArraySizedAlignedAndNothrowActivity) {
    void *preexisting = ::operator new(89);
    Counts calibration;
    constexpr auto alignment = std::align_val_t{64};
    {
        const AllocationScope scope(calibration);
        void *one = ::operator new(91);
        void *two = ::operator new[](92);
        void *three = ::operator new(93, std::nothrow);
        void *four = ::operator new[](94, std::nothrow);
        void *five = ::operator new(95, alignment);
        void *six = ::operator new[](96, alignment);
        void *seven = ::operator new(97, alignment, std::nothrow);
        void *eight = ::operator new[](98, alignment, std::nothrow);
        ::operator delete(preexisting);
        ::operator delete(one, 91);
        ::operator delete[](two);
        ::operator delete(three, std::nothrow);
        ::operator delete[](four, std::nothrow);
        ::operator delete(five, alignment);
        ::operator delete[](six, 96, alignment);
        ::operator delete(seven, alignment, std::nothrow);
        ::operator delete[](eight, alignment, std::nothrow);
    }
    void *later = ::operator new[](99);
    ::operator delete[](later);
    EXPECT_EQ(calibration.allocations, 8u);
    EXPECT_EQ(calibration.frees, 9u);
    EXPECT_EQ(active, nullptr);
}

TEST(M5TimbralMirrorRtSafetyTest, PreparedProcessingOverloadsAndResetNeverAllocateOrFree) {
    constexpr std::size_t maximum = 4096;
    enum Path { Planar, ChannelArray, External, Features, Interleaved, InterleavedExternal, Reset };
    for (auto path :
         {Planar, ChannelArray, External, Features, Interleaved, InterleavedExternal, Reset}) {
        SCOPED_TRACE(path);
        TimbralMirror mirror;
        TimbralMirrorControl control;
        mirror.prepare(maximum);
        std::array<float, maximum> left, right;
        std::array<float, maximum * 2> stereo;
        float *channels[] = {left.data(), right.data()};
        Counts measured;
        double gainSeen = 0;
        double outputDifference = 0;
        {
            const AllocationScope scope(measured);
            for (int block = 0; block < 64; ++block) {
                const auto bandDb = block % 2 == 0 ? 4.0 : -4.0;
                const auto revision = static_cast<std::uint64_t>(block / 17);
                const TimbralFeatures features{.balance = 0.25 * (block % 5),
                                               .activity = block % 4 != 0 ? 1.0 : 0.0,
                                               .revision = revision};
                mirror.setRevision(revision);
                control.setRevision(revision);
                mirror.setEnabled(block % 7 > 1);
                const BandGains targets{bandDb, -bandDb, bandDb, -bandDb};
                if (block % 4 != 0) {
                    mirror.setGains(targets);
                    control.setTargets(targets);
                } else {
                    mirror.setGains(BandGains{});
                    control.setControl(0.5, 0.0);
                }
                control.process(maximum);
                left.fill(0.4f);
                right.fill(-0.4f);
                for (std::size_t i = 0; i < maximum; ++i) {
                    stereo[2 * i] = left[i];
                    stereo[2 * i + 1] = right[i];
                }
                switch (path) {
                case Planar:
                    mirror.process(left.data(), right.data(), maximum);
                    break;
                case ChannelArray:
                    mirror.process(channels, 2, maximum);
                    break;
                case External:
                    mirror.process(left.data(), right.data(), maximum, control);
                    break;
                case Features:
                    mirror.process(left.data(), right.data(), maximum, features);
                    break;
                case Interleaved:
                    mirror.processStereoInPlace(stereo.data(), maximum);
                    left.back() = stereo[maximum * 2 - 2];
                    break;
                case InterleavedExternal:
                    mirror.processStereoInPlace(stereo.data(), maximum, control);
                    left.back() = stereo[maximum * 2 - 2];
                    break;
                case Reset:
                    mirror.process(left.data(), right.data(), maximum);
                    mirror.reset();
                    control.reset();
                    break;
                }
                gainSeen += std::abs(mirror.currentLowShelfDb());
                outputDifference += std::abs(left.back() - 0.4f);
            }
        }
        EXPECT_EQ(measured.allocations, 0u);
        EXPECT_EQ(measured.frees, 0u);
        EXPECT_GT(outputDifference, 0.01);
        if (path == Reset) {
            EXPECT_EQ(gainSeen, 0.0);
            EXPECT_FALSE(mirror.hasRequest());
        } else {
            EXPECT_GT(gainSeen, 1.0);
        }
    }
}
} // namespace
