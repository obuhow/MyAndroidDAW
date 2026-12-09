#include "dsp/m5/ModulationTimeline.h"

#include <cmath>
#include <limits>

namespace dsp::m5 {

namespace {

bool isFinite(const ModulationFrame &f) noexcept {
    if (!std::isfinite(f.freqHz))
        return false;
    if (!std::isfinite(f.centsDeviation))
        return false;
    if (!std::isfinite(f.pitchConfidence))
        return false;
    if (!std::isfinite(f.vocalEnvelope))
        return false;
    if (!std::isfinite(f.vocalRmsDb))
        return false;
    if (!std::isfinite(f.spectralCentroidHz))
        return false;
    if (!std::isfinite(f.spectralFlatness))
        return false;
    if (!std::isfinite(f.hnrDb))
        return false;
    if (!std::isfinite(f.vibratoRateHz))
        return false;
    if (!std::isfinite(f.bpm))
        return false;
    if (!std::isfinite(f.beatPhase))
        return false;
    for (const auto &an : f.activeNotes) {
        if (!std::isfinite(an.confidence))
            return false;
    }
    return true;
}

} // namespace

std::pair<bool, std::string>
ModulationTimeline::validate(const Config &cfg, const std::vector<ModulationFrame> &frames) {
    if (cfg.revision == 0) {
        return {false, "revision zero"};
    }
    if (cfg.sampleRate != 48000) {
        return {false, "unsupported sample rate"};
    }
    if (cfg.windowSize != 2048) {
        return {false, "window size"};
    }
    if (cfg.hopSize != 512) {
        return {false, "hop size"};
    }
    if (cfg.hopSize <= 0) {
        return {false, "hop size"};
    }
    if (cfg.sourceLength < 0) {
        return {false, "negative source length"};
    }
    if (cfg.storageBudgetBytes == 0) {
        return {false, "budget"};
    }

    std::int64_t expected = 0;
    if (cfg.sourceLength >= cfg.windowSize) {
        expected = 1 + (cfg.sourceLength - cfg.windowSize) / cfg.hopSize;
    }
    if (expected < 0) {
        return {false, "frame count"};
    }
    if (frames.size() != static_cast<std::size_t>(expected)) {
        return {false, "frame count"};
    }

    // checked storage budget
    if (frames.size() > cfg.storageBudgetBytes / sizeof(ModulationFrame)) {
        return {false, "storage budget"};
    }

    for (std::size_t i = 0; i < frames.size(); ++i) {
        if (frames[i].revision != cfg.revision) {
            return {false, "frame revision"};
        }
        if (!isFinite(frames[i])) {
            return {false, "nonfinite frame"};
        }
        // expected timestamp
        long long tsll = static_cast<long long>(cfg.windowSize) +
                         static_cast<long long>(i) * static_cast<long long>(cfg.hopSize);
        if (tsll > std::numeric_limits<std::int64_t>::max()) {
            return {false, "timestamp overflow"};
        }
        std::int64_t ts = static_cast<std::int64_t>(tsll);
        if (frames[i].frameIndex != ts) {
            return {false, "timestamp"};
        }
        if (ts < cfg.windowSize) {
            return {false, "sample bounds"};
        }
        if (ts > cfg.sourceLength) {
            return {false, "sample bounds"};
        }
        if (i > 0 && frames[i].frameIndex <= frames[i - 1].frameIndex) {
            return {false, "monotonic"};
        }
        if (i > 0) {
            std::int64_t diff = frames[i].frameIndex - frames[i - 1].frameIndex;
            if (diff != cfg.hopSize) {
                return {false, "hop spacing"};
            }
        }
    }

    // duplicate timestamp check covered by monotonic/hop.

    return {true, ""};
}

ModulationTimeline::ModulationTimeline(const Config &cfg, std::vector<ModulationFrame> frames) {
    auto res = validate(cfg, frames);
    if (!res.first) {
        valid_ = false;
        error_ = res.second;
        cfg_ = Config{};
        frames_.clear();
        return;
    }
    cfg_ = cfg;
    frames_ = std::move(frames);
    valid_ = true;
    error_.clear();
}

ModulationTimeline::CreateResult ModulationTimeline::create(const Config &cfg,
                                                            std::vector<ModulationFrame> frames) {
    CreateResult r;
    auto v = validate(cfg, frames);
    if (!v.first) {
        r.ok = false;
        r.error = v.second;
        r.timeline = ModulationTimeline{};
        return r;
    }
    r.ok = true;
    r.error.clear();
    r.timeline = ModulationTimeline(cfg, std::move(frames));
    return r;
}

ModulationTimeline ModulationTimeline::fromFrames(const Config &cfg,
                                                  std::vector<ModulationFrame> frames) {
    auto r = create(cfg, std::move(frames));
    return std::move(r.timeline);
}

const ModulationFrame &ModulationTimeline::frame(std::size_t index) const {
    // If invalid/out of range, return a static neutral? Better throw? Tests expect no crash.
    // We'll return frames_[index] if in range; else a static neutral.
    static const ModulationFrame kNeutral = ModulationFrame::neutral();
    if (index >= frames_.size()) {
        return kNeutral;
    }
    return frames_[index];
}

TimelineReader::TimelineReader(const ModulationTimeline &timeline) noexcept
    : timeline_(&timeline), expectedRevision_(timeline.revision()) {}

TimelineReader::TimelineReader(const ModulationTimeline &timeline,
                               std::uint64_t expectedRevision) noexcept
    : timeline_(&timeline), expectedRevision_(expectedRevision) {}

ModulationFrame TimelineReader::read(std::int64_t sample) const noexcept {
    const ModulationFrame neutralFrame = ModulationFrame::neutral();
    if (timeline_ == nullptr || !timeline_->valid()) {
        return neutralFrame;
    }
    if (expectedRevision_ == 0) {
        return neutralFrame;
    }
    if (timeline_->revision() != expectedRevision_) {
        return neutralFrame;
    }
    const std::int64_t N = timeline_->windowSize();
    const std::int64_t H = timeline_->hopSize();
    const std::int64_t L = timeline_->sourceLength();
    if (N <= 0 || H <= 0 || L < 0) {
        return neutralFrame;
    }
    if (sample < 0) {
        return neutralFrame;
    }
    if (sample < N) {
        return neutralFrame;
    }
    if (sample >= L) {
        return neutralFrame;
    }
    std::int64_t diff = sample - N;
    if (diff < 0) {
        return neutralFrame;
    }
    std::int64_t idx = diff / H;
    if (idx < 0 || static_cast<std::size_t>(idx) >= timeline_->frameCount()) {
        return neutralFrame;
    }
    return timeline_->frame(static_cast<std::size_t>(idx));
}

bool TimelineReader::hasApplicableFrame(std::int64_t sample) const noexcept {
    if (timeline_ == nullptr || !timeline_->valid())
        return false;
    if (expectedRevision_ == 0)
        return false;
    if (timeline_->revision() != expectedRevision_)
        return false;
    const std::int64_t N = timeline_->windowSize();
    const std::int64_t H = timeline_->hopSize();
    const std::int64_t L = timeline_->sourceLength();
    if (N <= 0 || H <= 0 || L < 0)
        return false;
    if (sample < 0 || sample < N || sample >= L)
        return false;
    std::int64_t diff = sample - N;
    std::int64_t idx = diff / H;
    if (idx < 0 || static_cast<std::size_t>(idx) >= timeline_->frameCount())
        return false;
    return true;
}

std::int64_t TimelineReader::nextBoundary(std::int64_t sample) const noexcept {
    std::int64_t N = 2048;
    std::int64_t H = 512;
    std::int64_t L = 0;
    if (timeline_ != nullptr && timeline_->valid()) {
        N = timeline_->windowSize();
        H = timeline_->hopSize();
        L = timeline_->sourceLength();
    }
    if (N <= 0 || H <= 0) {
        return sample;
    }
    if (L < 0)
        L = 0;
    if (sample < 0) {
        // first boundary
        if (N > L)
            return L;
        return N;
    }
    if (sample >= L) {
        return L;
    }
    if (sample < N) {
        if (N > L)
            return L;
        return N;
    }
    long long diff = static_cast<long long>(sample) - N;
    long long k = diff / H + 1;
    long long t = static_cast<long long>(N) + k * H;
    if (t < 0)
        return L;
    if (t > L)
        return L;
    return static_cast<std::int64_t>(t);
}

} // namespace dsp::m5