#include "dsp/m5/VoiceMasterMicroTuner.h"

#include "dsp/m5/MicroTunerControl.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace dsp::m5 {
namespace {
constexpr std::int32_t kSampleRate = 48000;
constexpr std::int64_t kControlHop = 512;
constexpr std::int64_t kCancelInterval = 4096;

struct ControlCursor {
    MicroTunerControl control;
    TimelineReader reader;
    std::int64_t sample = 0;
    std::int64_t nextEvent = 0;

    double next() noexcept {
        if (sample == nextEvent) {
            control.update(reader.read(sample), sample);
            nextEvent = reader.nextBoundary(sample);
            // After the timeline ends, let T2 age the invalid segment on
            // the control grid instead of holding the last applicable frame.
            if (nextEvent <= sample)
                nextEvent = sample + kControlHop;
        }
        ++sample;
        return control.tick();
    }

    static double read(void *context, std::int64_t) noexcept {
        return static_cast<ControlCursor *>(context)->next();
    }
};

struct ProviderCursor {
    MicroTunerControl control;
    const ModulationControlProvider *provider = nullptr;
    std::int64_t sample = 0;
    std::int64_t nextEvent = 0;
    bool failed = false;

    double next() noexcept {
        if (sample == nextEvent) {
            ModulationFrame frame = ModulationFrame::neutral();
            const auto status = provider == nullptr ? M5ControlStatus::Missing
                                                    : provider->lookupAtSample(sample, frame);
            if (status == M5ControlStatus::Valid || status == M5ControlStatus::Neutral) {
                control.update(frame, status == M5ControlStatus::Valid ? frame.frameIndex : sample);
            } else {
                failed = true;
            }
            const auto hop = provider == nullptr ? kControlHop : provider->hopSize();
            nextEvent = sample + (hop > 0 ? hop : kControlHop);
        }
        ++sample;
        return control.tick();
    }

    static double read(void *context, std::int64_t) noexcept {
        return static_cast<ProviderCursor *>(context)->next();
    }
};

float finiteUnit(float value, float fallback) noexcept {
    return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : fallback;
}
} // namespace

VoiceMasterMicroTuner::VoiceMasterMicroTuner(const MicroTunerConfig &cfg) { setConfig(cfg); }

void VoiceMasterMicroTuner::setConfig(const MicroTunerConfig &cfg) {
    cfg_ = cfg;
    cfg_.followAmount01 = finiteUnit(cfg.followAmount01, 0.0f);
    cfg_.confidenceThreshold = finiteUnit(cfg.confidenceThreshold, 0.7f);
    reset();
}

void VoiceMasterMicroTuner::reset() noexcept {
    currentShiftCents_ = 0.0f;
    estimatedCenterCents_ = 0.0f;
}

PitchRenderStatus VoiceMasterMicroTuner::render(const PitchRenderBuffers &pcm,
                                                const ModulationTimeline &timeline,
                                                std::uint64_t expectedRevision,
                                                std::int64_t projectStart,
                                                PitchRenderCancellation cancellation) {
    if (!pcm.valid())
        return PitchRenderStatus::InvalidBuffers;
    if (pcm.sourceLeft.size() > static_cast<std::size_t>(PitchShiftKernel::kMaxFrames))
        return PitchRenderStatus::InvalidRange;
    return renderWithControl(
        pcm.sourceLeft.size(), timeline, expectedRevision, projectStart, cancellation,
        [&](auto trajectory) { return PitchShiftKernel::render(pcm, trajectory, cancellation); });
}

PitchRenderStatus VoiceMasterMicroTuner::render(const PitchRenderBuffers &pcm,
                                                const ModulationControlProvider &provider,
                                                std::uint64_t expectedRevision,
                                                std::int64_t projectStart,
                                                PitchRenderCancellation cancellation) {
    if (!pcm.valid())
        return PitchRenderStatus::InvalidBuffers;
    if (pcm.sourceLeft.size() > static_cast<std::size_t>(PitchShiftKernel::kMaxFrames))
        return PitchRenderStatus::InvalidRange;
    return renderWithProvider(static_cast<std::int64_t>(pcm.sourceLeft.size()), provider,
                              expectedRevision, projectStart, cancellation, [&](auto trajectory) {
                                  return PitchShiftKernel::render(pcm, trajectory, cancellation);
                              });
}

PitchRenderStatus VoiceMasterMicroTuner::renderContinuous(
    RenderStereoSource source, RenderStereoSink sink, std::int64_t frames,
    const ModulationTimeline &timeline, std::uint64_t expectedRevision, std::int64_t projectStart,
    std::size_t partition, PitchRenderCancellation cancellation) {
    if (partition == 0 || partition > M5RenderSession::kMaxPartition)
        return PitchRenderStatus::InvalidRange;
    if (frames > 0 && (!source.read || !sink.write))
        return PitchRenderStatus::InvalidBuffers;
    return renderWithControl(
        frames, timeline, expectedRevision, projectStart, cancellation, [&](auto trajectory) {
            M5RenderSession session(frames, source, trajectory);
            std::array<float, M5RenderSession::kMaxPartition> left, right;
            for (std::int64_t first = 0; first < frames;) {
                const auto count = std::min<std::int64_t>(partition, frames - first);
                auto l = std::span(left).first(count);
                auto r = std::span(right).first(count);
                const auto status = session.read(l, r, cancellation);
                if (status == M5RenderSession::Status::Cancelled)
                    return PitchRenderStatus::Cancelled;
                if (status != M5RenderSession::Status::Complete ||
                    !sink.write(sink.context, first, l, r))
                    return PitchRenderStatus::InvalidBuffers;
                first += count;
            }
            return cancellation.requested() ? PitchRenderStatus::Cancelled
                                            : PitchRenderStatus::Complete;
        });
}

PitchRenderStatus VoiceMasterMicroTuner::renderContinuous(
    RenderStereoSource source, RenderStereoSink sink, std::int64_t frames,
    const ModulationControlProvider &provider, std::uint64_t expectedRevision,
    std::int64_t projectStart, std::size_t partition, PitchRenderCancellation cancellation) {
    if (partition == 0 || partition > M5RenderSession::kMaxPartition)
        return PitchRenderStatus::InvalidRange;
    if (frames > 0 && (!source.read || !sink.write))
        return PitchRenderStatus::InvalidBuffers;
    return renderWithProvider(
        frames, provider, expectedRevision, projectStart, cancellation, [&](auto trajectory) {
            M5RenderSession session(frames, source, trajectory);
            std::array<float, M5RenderSession::kMaxPartition> left, right;
            for (std::int64_t first = 0; first < frames;) {
                const auto count = std::min<std::int64_t>(partition, frames - first);
                auto l = std::span(left).first(static_cast<std::size_t>(count));
                auto r = std::span(right).first(static_cast<std::size_t>(count));
                const auto status = session.read(l, r, cancellation);
                if (status == M5RenderSession::Status::Cancelled)
                    return PitchRenderStatus::Cancelled;
                if (status != M5RenderSession::Status::Complete ||
                    !sink.write(sink.context, first, l, r))
                    return PitchRenderStatus::InvalidBuffers;
                first += count;
            }
            return cancellation.requested() ? PitchRenderStatus::Cancelled
                                            : PitchRenderStatus::Complete;
        });
}

template <typename Render>
PitchRenderStatus
VoiceMasterMicroTuner::renderWithControl(std::int64_t frames, const ModulationTimeline &timeline,
                                         std::uint64_t expectedRevision, std::int64_t projectStart,
                                         PitchRenderCancellation cancellation, Render render) {
    if (projectStart < 0 || projectStart > PitchShiftKernel::kMaxFrames || frames < 0 ||
        frames > PitchShiftKernel::kMaxFrames - projectStart)
        return PitchRenderStatus::InvalidRange;
    if (cancellation.requested())
        return PitchRenderStatus::Cancelled;

    const bool enabled = cfg_.followAmount01 > 0;
    if (enabled && cfg_.sampleRate != kSampleRate)
        return PitchRenderStatus::UnsupportedRate;
    const bool hasControl =
        timeline.valid() && timeline.revision() == expectedRevision && expectedRevision != 0;
    if (!enabled || !hasControl || frames == 0) {
        const auto result = render(PitchShiftKernel::Trajectory{});
        if (result == PitchRenderStatus::Complete)
            reset();
        return result;
    }

    MicroTunerControlConfig config;
    config.sampleRate = kSampleRate;
    config.hopSize = timeline.hopSize();
    config.confidenceThreshold = cfg_.confidenceThreshold;
    config.follow = cfg_.followAmount01;
    ControlCursor cursor{MicroTunerControl(config), TimelineReader(timeline, expectedRevision)};
    for (std::int64_t i = 0; i < projectStart; ++i) {
        if (i % kCancelInterval == 0 && cancellation.requested())
            return PitchRenderStatus::Cancelled;
        cursor.next();
    }

    // Check for exact whole-render identity without storing the trajectory.
    // Mixed zero/nonzero requests use the same spectral state throughout.
    auto probe = cursor;
    bool shifts = false;
    for (std::int64_t i = 0; i < frames; ++i) {
        if (i % kCancelInterval == 0 && cancellation.requested())
            return PitchRenderStatus::Cancelled;
        if (probe.next() != 0.0) {
            shifts = true;
            break;
        }
    }
    const auto trajectory = shifts ? PitchShiftKernel::Trajectory{&cursor, &ControlCursor::read}
                                   : PitchShiftKernel::Trajectory{};
    const auto result = render(trajectory);
    if (result == PitchRenderStatus::Complete) {
        const auto &control = shifts ? cursor.control : probe.control;
        currentShiftCents_ = static_cast<float>(control.commandCents());
        estimatedCenterCents_ = static_cast<float>(control.filteredResidual());
    }
    return result;
}

template <typename Render>
PitchRenderStatus VoiceMasterMicroTuner::renderWithProvider(
    std::int64_t frames, const ModulationControlProvider &provider, std::uint64_t expectedRevision,
    std::int64_t projectStart, PitchRenderCancellation cancellation, Render render) {
    if (projectStart < 0 || projectStart > PitchShiftKernel::kMaxFrames || frames < 0 ||
        frames > PitchShiftKernel::kMaxFrames - projectStart)
        return PitchRenderStatus::InvalidRange;
    if (cancellation.requested())
        return PitchRenderStatus::Cancelled;
    const bool enabled = cfg_.followAmount01 > 0;
    if (enabled && cfg_.sampleRate != kSampleRate)
        return PitchRenderStatus::UnsupportedRate;
    const bool hasControl = provider.identity() == expectedRevision && expectedRevision != 0 &&
                            provider.frameCount() != 0;
    if (!enabled || !hasControl || frames == 0) {
        const auto result = render(PitchShiftKernel::Trajectory{});
        if (result == PitchRenderStatus::Complete)
            reset();
        return result;
    }
    MicroTunerControlConfig config;
    config.sampleRate = kSampleRate;
    config.hopSize = provider.hopSize();
    config.confidenceThreshold = cfg_.confidenceThreshold;
    config.follow = cfg_.followAmount01;
    ProviderCursor cursor{MicroTunerControl(config), &provider,
                          std::min(projectStart, provider.firstFrameSample()),
                          provider.firstFrameSample(), false};
    for (auto i = cursor.sample; i < projectStart; ++i) {
        if (i % kCancelInterval == 0 && cancellation.requested())
            return PitchRenderStatus::Cancelled;
        cursor.next();
    }
    auto probe = cursor;
    bool shifts = false;
    for (std::int64_t i = 0; i < frames; ++i) {
        if (i % kCancelInterval == 0 && cancellation.requested())
            return PitchRenderStatus::Cancelled;
        if (probe.next() != 0.0) {
            shifts = true;
            break;
        }
    }
    if (cursor.failed || probe.failed)
        return PitchRenderStatus::InvalidBuffers;
    const auto trajectory = shifts ? PitchShiftKernel::Trajectory{&cursor, &ProviderCursor::read}
                                   : PitchShiftKernel::Trajectory{};
    const auto result = render(trajectory);
    if (result == PitchRenderStatus::Complete) {
        const auto &control = shifts ? cursor.control : probe.control;
        currentShiftCents_ = static_cast<float>(control.commandCents());
        estimatedCenterCents_ = static_cast<float>(control.filteredResidual());
        if (cursor.failed)
            return PitchRenderStatus::InvalidBuffers;
    }
    return result;
}

std::int32_t VoiceMasterMicroTuner::latencySamples() const noexcept { return 0; }

float VoiceMasterMicroTuner::currentShiftCents() const noexcept { return currentShiftCents_; }

float VoiceMasterMicroTuner::estimatedCenterCents() const noexcept { return estimatedCenterCents_; }

} // namespace dsp::m5
