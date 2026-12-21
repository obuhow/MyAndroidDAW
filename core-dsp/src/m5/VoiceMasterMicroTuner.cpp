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

struct HarmonicReference {
    const HarmonicControlProvider *provider = nullptr;
    std::uint64_t revision = 0;

    double correction(const ModulationFrame &vocal, std::int64_t sample) const noexcept {
        if (!provider || revision == 0 || provider->identity() != revision || vocal.midiNote < 0 ||
            vocal.midiNote > 127 || !(vocal.validFlags & ModulationFrame::ValidPitch))
            return 0.0;
        HarmonicContextFrame harmony{};
        if (provider->lookupAtSample(sample, harmony) != M5ControlStatus::Valid ||
            harmony.revision != revision || harmony.frameIndex > sample)
            return 0.0;
        int anchor = -1;
        if ((harmony.validFlags & HarmonicContextFrame::ValidBass) && harmony.bassMidiNote >= 0 &&
            harmony.bassMidiNote <= 127)
            anchor = harmony.bassMidiNote % 12;
        else if ((harmony.validFlags & HarmonicContextFrame::ValidKey) && harmony.keyRoot < 12 &&
                 (harmony.scale == Scale::Major || harmony.scale == Scale::Minor))
            anchor = harmony.keyRoot;
        if (anchor < 0)
            return 0.0;
        constexpr std::array<double, 12> ratios{1.0,       0.0,       0.0, 6.0 / 5.0,
                                                5.0 / 4.0, 0.0,       0.0, 3.0 / 2.0,
                                                8.0 / 5.0, 5.0 / 3.0, 0.0, 0.0};
        const auto interval = (anchor + 12 - vocal.midiNote % 12) % 12;
        const auto ratio = ratios[interval];
        return ratio != 0.0 ? 1200.0 * std::log2(ratio) - 100.0 * interval : 0.0;
    }
};

MicroTunerControlConfig controlConfig(const MicroTunerConfig &config, std::int32_t hop) noexcept {
    MicroTunerControlConfig control{.sampleRate = kSampleRate,
                                    .hopSize = hop,
                                    .confidenceThreshold = config.confidenceThreshold,
                                    .follow = config.followAmount01};
    if (config.applyAuthoredCommand)
        control.authored = MicroTunerControlConfig::AuthoredCommand{
            config.slewCentsPerSec, config.fusionFrictionCents, config.maxShiftCents};
    return control;
}

struct ControlCursor {
    MicroTunerControl control;
    TimelineReader reader;
    HarmonicReference harmony;
    std::int64_t sample = 0;
    std::int64_t nextEvent = 0;

    double next() noexcept {
        if (sample == nextEvent) {
            const auto frame = reader.read(sample);
            control.update(frame, sample, harmony.correction(frame, sample));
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
    HarmonicReference harmony;
    std::int64_t sample = 0;
    std::int64_t nextEvent = 0;
    bool failed = false;

    double next() noexcept {
        if (sample == nextEvent) {
            ModulationFrame frame = ModulationFrame::neutral();
            const auto status = provider == nullptr ? M5ControlStatus::Missing
                                                    : provider->lookupAtSample(sample, frame);
            if (status == M5ControlStatus::Valid || status == M5ControlStatus::Neutral) {
                control.update(frame, status == M5ControlStatus::Valid ? frame.frameIndex : sample,
                               harmony.correction(frame, sample));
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

VoiceMasterMicroTuner::VoiceMasterMicroTuner(const MicroTunerConfig &cfg,
                                             const HarmonicControlProvider *harmonic,
                                             std::uint64_t harmonicRevision)
    : harmonic_(harmonic), harmonicRevision_(harmonicRevision) {
    setConfig(cfg);
}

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

    const bool enabled =
        cfg_.followAmount01 > 0 && (!cfg_.applyAuthoredCommand || cfg_.maxShiftCents != 0.0f);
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

    const bool ji = cfg_.applyAuthoredCommand && cfg_.justIntonation &&
                    cfg_.jiScope == MicroTunerConfig::JiScope::TrackGlobal;
    ControlCursor cursor{MicroTunerControl(controlConfig(cfg_, timeline.hopSize())),
                         TimelineReader(timeline, expectedRevision),
                         {ji ? harmonic_ : nullptr, harmonicRevision_}};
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
    const bool enabled =
        cfg_.followAmount01 > 0 && (!cfg_.applyAuthoredCommand || cfg_.maxShiftCents != 0.0f);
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
    const bool ji = cfg_.applyAuthoredCommand && cfg_.justIntonation &&
                    cfg_.jiScope == MicroTunerConfig::JiScope::TrackGlobal;
    ProviderCursor cursor{MicroTunerControl(controlConfig(cfg_, provider.hopSize())),
                          &provider,
                          {ji ? harmonic_ : nullptr, harmonicRevision_},
                          std::min(projectStart, provider.firstFrameSample()),
                          provider.firstFrameSample()};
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
