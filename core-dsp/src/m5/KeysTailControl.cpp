#include "dsp/m5/KeysTailControl.h"

#include <algorithm>
#include <cmath>

namespace dsp::m5 {
namespace {

constexpr std::int64_t kAnalysisRate = 48000;

bool inRange(float value, float low, float high) noexcept {
    return std::isfinite(value) && value >= low && value <= high;
}

} // namespace

bool KeysTailControl::supportedRate(int sampleRate) noexcept {
    return sampleRate == 44100 || sampleRate == 48000;
}

bool KeysTailControl::validateConfig(const KeysTailReturnConfig &cfg, int sampleRate) noexcept {
    return supportedRate(sampleRate) && inRange(cfg.followAmount01, 0, 1) &&
           inRange(cfg.maxShiftCents, 0, 50) && inRange(cfg.returnLevelDb, -24, 0) &&
           inRange(cfg.tailHpfHz, 120, 500) && inRange(cfg.tailLpfHz, 3000, 12000) &&
           inRange(cfg.holdMs, 100, 1500) && inRange(cfg.releaseMs, 30, 400);
}

std::int64_t KeysTailControl::analysisSample(std::int64_t sample, int rate) noexcept {
    return supportedRate(rate) && sample >= 0 && sample <= kMaxProjectSample
               ? sample * kAnalysisRate / rate
               : -1;
}

std::int64_t KeysTailControl::projectSample(std::int64_t sample, int rate) noexcept {
    if (!supportedRate(rate) || sample < 0)
        return -1;
    if (sample > analysisSample(kMaxProjectSample, rate))
        return kMaxProjectSample + 1;
    return (sample * rate + kAnalysisRate - 1) / kAnalysisRate;
}

bool KeysTailControl::prepare(const KeysTailReturnConfig &cfg, int rate,
                              const ModulationTimeline *timeline, std::uint64_t revision) noexcept {
    if (!validateConfig(cfg, rate))
        return false;
    config_ = cfg;
    sampleRate_ = rate;
    holdSamples_ = std::llround(static_cast<double>(cfg.holdMs) * rate / 1000.0);
    releaseFactor_ =
        std::exp(std::log(0.05) / (static_cast<double>(cfg.releaseMs) * rate / 1000.0));
    sample_ = 0;
    cents_ = 0;
    valid_ = false;
    invalidSince_ = 0;
    tuner_.reset();
    reader_ = {};
    provider_ = nullptr;
    analysisEnd_ = 0;
    nextEvent_ = kMaxProjectSample + 1;
    if (timeline && timeline->valid() && !timeline->empty() && revision != 0 &&
        timeline->revision() == revision && cfg.followAmount01 != 0 && cfg.maxShiftCents != 0) {
        reader_ = TimelineReader(*timeline, revision);
        analysisEnd_ = projectSample(timeline->sourceLength(), rate);
        nextEvent_ = projectSample(timeline->windowSize(), rate);
    }
    return true;
}

bool KeysTailControl::prepare(const KeysTailReturnConfig &cfg, int rate,
                              const ModulationControlProvider *provider,
                              std::uint64_t revision) noexcept {
    if (!validateConfig(cfg, rate))
        return false;
    config_ = cfg;
    sampleRate_ = rate;
    holdSamples_ = std::llround(static_cast<double>(cfg.holdMs) * rate / 1000.0);
    releaseFactor_ =
        std::exp(std::log(0.05) / (static_cast<double>(cfg.releaseMs) * rate / 1000.0));
    sample_ = 0;
    cents_ = 0;
    valid_ = false;
    invalidSince_ = 0;
    tuner_.reset();
    reader_ = {};
    provider_ = nullptr;
    analysisEnd_ = 0;
    nextEvent_ = kMaxProjectSample + 1;
    if (provider != nullptr && provider->identity() == revision && revision != 0 &&
        provider->frameCount() != 0 && cfg.followAmount01 != 0 && cfg.maxShiftCents != 0) {
        provider_ = provider;
        analysisEnd_ = projectSample(provider->sourceRange(), rate);
        nextEvent_ = projectSample(provider->firstFrameSample(), rate);
        if (analysisEnd_ < 0 || nextEvent_ < 0)
            provider_ = nullptr;
    }
    return true;
}

bool KeysTailControl::advanceTo(std::int64_t sample, PitchRenderCancellation stop) noexcept {
    if (sample < sample_ || sample > kMaxProjectSample || stop.requested())
        return false;
    while (sample_ < sample) {
        if (stop.requested())
            return false;
        // The initial prefix and post-release suffix are silent and need no per-sample replay.
        if (cents_ == 0 && !valid_ && sample_ < nextEvent_) {
            sample_ = std::min(sample, nextEvent_);
            continue;
        }
        const auto end = std::min(sample, sample_ + 4096);
        while (sample_ < end)
            tick();
    }
    return true;
}

double KeysTailControl::tick() noexcept {
    if (sample_ >= kMaxProjectSample)
        return 0;
    const auto analysis = analysisSample(sample_, sampleRate_);
    if (sample_ == nextEvent_) {
        ModulationFrame frame = ModulationFrame::neutral();
        if (provider_ != nullptr) {
            if (provider_->lookupAtSample(analysis, frame) != M5ControlStatus::Valid)
                frame = ModulationFrame::neutral();
        } else {
            frame = reader_.read(analysis);
        }
        // Use frame timestamps rather than the rounded render clock for T2's filter state.
        const auto boundary =
            provider_ != nullptr ? analysis + provider_->hopSize() : reader_.nextBoundary(analysis);
        const auto effective = frame.revision != 0 ? frame.frameIndex : analysis;
        tuner_.update(frame, effective);
        if (valid_ && !tuner_.validPitch())
            invalidSince_ = sample_;
        valid_ = tuner_.validPitch();
        nextEvent_ = sample_ < analysisEnd_ && boundary > analysis
                         ? projectSample(boundary, sampleRate_)
                         : kMaxProjectSample + 1;
    }
    if (valid_) {
        const auto end = analysisSample(sample_ + 1, sampleRate_);
        double command = tuner_.tick();
        if (end - analysis == 2)
            command = tuner_.tick();
        const double limit = config_.maxShiftCents;
        cents_ = std::clamp(command * config_.followAmount01, -limit, limit);
    } else if (sample_ - invalidSince_ >= holdSamples_) {
        cents_ *= releaseFactor_;
        if (std::abs(cents_) <= kNeutralCents)
            cents_ = 0;
    }
    ++sample_;
    return cents_;
}

} // namespace dsp::m5
