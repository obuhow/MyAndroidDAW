#include "dsp/m5/VoiceMasterMicroTuner.h"

#include "dsp/m5/MicroTunerControl.h"

#include <algorithm>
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
    if (projectStart < 0 || projectStart > PitchShiftKernel::kMaxFrames ||
        pcm.sourceLeft.size() >
            static_cast<std::size_t>(PitchShiftKernel::kMaxFrames - projectStart))
        return PitchRenderStatus::InvalidRange;
    if (cancellation.requested())
        return PitchRenderStatus::Cancelled;

    const bool enabled = cfg_.followAmount01 > 0;
    if (enabled && cfg_.sampleRate != kSampleRate)
        return PitchRenderStatus::UnsupportedRate;
    const bool hasControl =
        timeline.valid() && timeline.revision() == expectedRevision && expectedRevision != 0;
    if (!enabled || !hasControl || pcm.sourceLeft.empty()) {
        const auto result = PitchShiftKernel::render(pcm, {}, cancellation);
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
    for (std::size_t i = 0; i < pcm.sourceLeft.size(); ++i) {
        if (i % kCancelInterval == 0 && cancellation.requested())
            return PitchRenderStatus::Cancelled;
        if (probe.next() != 0.0) {
            shifts = true;
            break;
        }
    }
    const auto trajectory = shifts ? PitchShiftKernel::Trajectory{&cursor, &ControlCursor::read}
                                   : PitchShiftKernel::Trajectory{};
    const auto result = PitchShiftKernel::render(pcm, trajectory, cancellation);
    if (result == PitchRenderStatus::Complete) {
        const auto &control = shifts ? cursor.control : probe.control;
        currentShiftCents_ = static_cast<float>(control.commandCents());
        estimatedCenterCents_ = static_cast<float>(control.filteredResidual());
    }
    return result;
}

std::int32_t VoiceMasterMicroTuner::latencySamples() const noexcept { return 0; }

float VoiceMasterMicroTuner::currentShiftCents() const noexcept { return currentShiftCents_; }

float VoiceMasterMicroTuner::estimatedCenterCents() const noexcept { return estimatedCenterCents_; }

} // namespace dsp::m5
