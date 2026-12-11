#pragma once

#include "dsp/m5/PitchShiftKernel.h"

#include <memory>

namespace dsp::m5 {

// Synchronous, non-RT, sequential PCM producer. Coordinates are relative to
// the session's first frame. Both output spans must be filled on success.
struct RenderStereoSource {
    void *context = nullptr;
    bool (*read)(void *, std::int64_t, std::span<float>, std::span<float>) = nullptr;
};

// A non-RT consumer of complete, sequential, session-relative partitions.
struct RenderStereoSink {
    void *context = nullptr;
    bool (*write)(void *, std::int64_t, std::span<const float>, std::span<const float>) = nullptr;
};

// A continuous pull render. Source and trajectory state must outlive the session.
// A failed or cancelled render is terminal; discard the enclosing temp output.
class M5RenderSession {
  public:
    static constexpr std::size_t kMaxPartition = 4096;
    enum class Status { Complete, Cancelled, InvalidRange, SourceFailed };

    M5RenderSession(std::int64_t frames, RenderStereoSource source,
                    PitchShiftKernel::Trajectory trajectory = {});
    ~M5RenderSession();

    Status read(std::span<float> left, std::span<float> right,
                PitchRenderCancellation cancellation = {});
    std::int64_t position() const noexcept { return output_; }

  private:
    struct SpectralState;
    std::unique_ptr<SpectralState> spectral_;
    RenderStereoSource source_;
    std::int64_t length_;
    std::int64_t output_ = 0;
    Status failure_ = Status::Complete;
};

} // namespace dsp::m5
