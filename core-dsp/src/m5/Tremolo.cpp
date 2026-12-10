#include "dsp/m5/Tremolo.h"

#include "M5BreathGlueShared.h"

namespace dsp::m5 {
namespace {
using namespace breath_glue;

bool valid(const TremoloConfig &c) noexcept {
    return supported(c.sampleRate) && within(c.depth, 0, 1) && within(c.strength, 0, 1) &&
           (c.rateHz == 0 || within(c.rateHz, .5, 8)) &&
           (c.division == 1 || c.division == 2 || c.division == 4) &&
           (c.stereoPhaseDeg == 0 || c.stereoPhaseDeg == 90 || c.stereoPhaseDeg == 180);
}
} // namespace

bool Tremolo::prepare(const TremoloConfig &c) noexcept {
    if (!valid(c)) {
        return false;
    }
    config_ = c;
    revision_ = 0;
    invRate_ = 1.0 / c.sampleRate;
    rampSamples_ = c.sampleRate / 50;
    prepareSine(sine_);
    prepareDb(gains_, -1.5);
    reset();
    return true;
}

bool Tremolo::setConfig(const TremoloConfig &c) noexcept {
    if (!rampSamples_ || c.sampleRate != config_.sampleRate || !valid(c)) {
        return false;
    }
    config_ = c;
    refreshTargets();
    return true;
}

void Tremolo::reset() noexcept {
    frame_ = ModulationFrame::neutral();
    phase_ = 0;
    rate_.reset(.5);
    stereo_.reset(config_.stereoPhaseDeg / 360);
    depth_.reset(0);
    if (rampSamples_) {
        refreshTargets();
        rate_.reset(rate_.target);
        depth_.reset(depth_.target);
    }
}

void Tremolo::anchorProjectPhase(std::int64_t sample) noexcept {
    const long double cycles = static_cast<long double>(std::max<std::int64_t>(0, sample)) *
                               effectiveRateHz() / config_.sampleRate;
    phase_ = wrap(static_cast<double>(cycles - std::floor(cycles)));
}

void Tremolo::setEnabled(bool enabled) noexcept {
    config_.enabled = enabled;
    if (rampSamples_) {
        refreshTargets();
    }
}

void Tremolo::setRevision(std::uint64_t revision) noexcept {
    if (revision_ != revision) {
        revision_ = revision;
        updateContext(ModulationFrame::neutral());
    }
}

void Tremolo::updateContext(const ModulationFrame &frame) noexcept {
    if (rampSamples_) {
        frame_ = revision_ && frame.revision == revision_ ? frame : ModulationFrame::neutral();
        refreshTargets();
    }
}

void Tremolo::refreshTargets() noexcept {
    double requested = config_.rateHz;
    if (requested == 0) {
        if (config_.vibratoFollow && (frame_.validFlags & ModulationFrame::ValidVibrato) &&
            within(frame_.vibratoRateHz, 4, 7)) {
            requested = frame_.vibratoRateHz;
        } else if ((frame_.validFlags & ModulationFrame::ValidTempo) && std::isfinite(frame_.bpm) &&
                   frame_.bpm > 0) {
            requested = static_cast<double>(frame_.bpm) * config_.division / 60;
        }
    }
    rateValid_ = requested > 0;
    rateClamped_ = rateValid_ && !within(requested, .5, 8);
    if (rateValid_) {
        rate_.set(std::clamp(requested, .5, 8.0), rampSamples_ * (config_.rateHz == 0 ? 5 : 1));
    }
    depth_.set(config_.enabled && rateValid_ ? config_.depth * config_.strength : 0, rampSamples_);
    stereo_.set(config_.stereoPhaseDeg / 360, rampSamples_);
}

void Tremolo::process(const float *inL, const float *inR, float *outL, float *outR,
                      std::size_t frames) noexcept {
    for (std::size_t i = 0; i < frames; ++i) {
        const double left = pcm(inL[i]), right = pcm(inR[i]);
        const double depth = std::clamp(depth_.tick(), 0.0, 1.0);
        const double offset = stereo_.tick();
        const double scaled = depth * (gains_.size() - 1) / 2;
        const auto gain = [&](double phase) {
            return lookup(gains_, scaled * (1 + lookup(sine_, phase * 4096)));
        };
        outL[i] = static_cast<float>(depth == 0 ? left : left * gain(phase_));
        outR[i] = static_cast<float>(depth == 0 ? right : right * gain(wrap(phase_ + offset)));
        phase_ = wrap(phase_ + rate_.tick() * invRate_);
    }
}
} // namespace dsp::m5
