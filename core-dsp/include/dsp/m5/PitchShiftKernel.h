#pragma once

#include <atomic>
#include <cstdint>
#include <span>

namespace dsp::m5 {

enum class PitchRenderStatus { Complete, Cancelled, InvalidBuffers, InvalidRange, UnsupportedRate };

struct PitchRenderCancellation {
    // Optional caller-owned flag that must outlive the synchronous render.
    const std::atomic_bool *flag = nullptr;
    bool requested() const noexcept { return flag && flag->load(std::memory_order_relaxed); }
};

struct PitchRenderBuffers {
    std::span<const float> sourceLeft, sourceRight;
    std::span<float> outputLeft, outputRight;

    // Source channels may alias each other. Output must be disjoint from
    // both sources and from the other output channel.
    bool valid() const noexcept;
};

// Replaceable non-RT DSP boundary. The kernel consumes aligned PCM and
// commands in render-relative sample order, without knowledge of T1 or follow.
class PitchShiftKernel {
  public:
    static constexpr std::int64_t kMaxFrames = INT32_MAX;

    struct Trajectory {
        void *context = nullptr;
        // Called once per source sample in ascending order. Null means the
        // entire render is neutral and uses an exact PCM copy.
        double (*centsAt)(void *, std::int64_t) noexcept = nullptr;
    };

    // Allocates fixed-size scratch and writes exactly one output frame per
    // source frame on success. Discard partial output on cancellation.
    static PitchRenderStatus render(const PitchRenderBuffers &pcm, Trajectory trajectory,
                                    PitchRenderCancellation cancellation = {});
};

} // namespace dsp::m5
