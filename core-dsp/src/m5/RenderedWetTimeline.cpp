#include "dsp/m5/RenderedWetTimeline.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace dsp::m5 {

RenderedWetTimeline::RenderedWetTimeline(RenderedWetIdentity identity,
                                         std::vector<float> &&pcm) noexcept
    : identity_(identity), pcm_(std::move(pcm)) {}

RenderedWetStatus RenderedWetReader::read(const RenderedWetIdentity &expected, std::int64_t start,
                                          std::span<float> output) const noexcept {
    const auto frames = static_cast<std::int64_t>(output.size() / 2);
    if (output.size() % 2 || output.size() > 2 * kMaxReadFrames)
        return RenderedWetStatus::Failed;
    std::fill(output.begin(), output.end(), 0.0f);
    if (!timeline_)
        return RenderedWetStatus::Missing;
    if (expected != timeline_->identity_)
        return RenderedWetStatus::Stale;
    if (start > std::numeric_limits<std::int64_t>::max() - frames)
        return RenderedWetStatus::Missing;
    const auto first = std::max(start, expected.startSample);
    const auto end = std::min(start + frames, expected.endSample);
    if (first >= end)
        return RenderedWetStatus::Missing;
    std::copy_n(timeline_->pcm_.data() + 2 * (first - expected.startSample), 2 * (end - first),
                output.data() + 2 * (first - start));
    return RenderedWetStatus::Ready;
}

} // namespace dsp::m5
