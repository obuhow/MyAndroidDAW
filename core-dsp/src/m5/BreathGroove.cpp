#include "dsp/m5/BreathGroove.h"

#include "M5BreathGlueShared.h"

namespace dsp::m5 {
namespace {
using namespace breath_glue;
constexpr double minCutoff = 20;

bool valid(const BreathGrooveConfig &c) noexcept {
    return supported(c.sampleRate) && within(c.attackMs, 10, 20) && within(c.releaseMs, 120, 250) &&
           within(c.maxDuckDb, 0, 2.5) && within(c.filterMinHz, minCutoff, c.filterMaxHz) &&
           c.filterMaxHz <= .45 * c.sampleRate && within(c.filterDepth, 0, 1) &&
           within(c.strength, 0, 1);
}
} // namespace

bool BreathGroove::prepare(const BreathGrooveConfig &c) noexcept {
    if (!valid(c)) {
        return false;
    }
    config_ = c;
    rampSamples_ = c.sampleRate / 50;
    poleScale_ = (poles_.size() - 1) / (.45 * c.sampleRate - minCutoff);
    for (std::size_t i = 0; i < poles_.size(); ++i) {
        poles_[i] = std::exp(-2 * std::numbers::pi * (minCutoff + i / poleScale_) / c.sampleRate);
    }
    constexpr double logFivePercent = -2.9957322735539909934;
    for (std::size_t i = 0; i < attacks_.size(); ++i) {
        const double f = static_cast<double>(i) / (attacks_.size() - 1);
        attacks_[i] = std::exp(logFivePercent * 1000 / (c.sampleRate * (10 + 10 * f)));
        releases_[i] = std::exp(logFivePercent * 1000 / (c.sampleRate * (120 + 130 * f)));
    }
    prepareDb(gains_, -2.5);
    updateCoefficients();
    revision_ = 0;
    reset();
    return true;
}

void BreathGroove::updateCoefficients() noexcept {
    attack_ = lookup(attacks_, (config_.attackMs - 10) * (attacks_.size() - 1) / 10);
    release_ = lookup(releases_, (config_.releaseMs - 120) * (releases_.size() - 1) / 130);
}

bool BreathGroove::setConfig(const BreathGrooveConfig &c) noexcept {
    if (!rampSamples_ || c.sampleRate != config_.sampleRate || !valid(c)) {
        return false;
    }
    config_ = c;
    updateCoefficients();
    enabled_.set(c.enabled, rampSamples_);
    bellows_.set(c.bellowsPolarity, rampSamples_);
    duck_.set(c.strength * c.maxDuckDb, rampSamples_);
    depth_.set(c.strength * c.filterDepth, rampSamples_);
    minHz_.set(c.filterMinHz, rampSamples_);
    maxHz_.set(c.filterMaxHz, rampSamples_);
    return true;
}

void BreathGroove::reset() noexcept {
    envelope_ = target_ = duckDb_ = filterMix_ = 0;
    cutoff_ = config_.filterMaxHz;
    state_ = {};
    enabled_.reset(config_.enabled && rampSamples_);
    gate_.reset(0);
    bellows_.reset(config_.bellowsPolarity);
    duck_.reset(config_.strength * config_.maxDuckDb);
    depth_.reset(config_.strength * config_.filterDepth);
    minHz_.reset(config_.filterMinHz);
    maxHz_.reset(config_.filterMaxHz);
}

void BreathGroove::setEnabled(bool enabled) noexcept {
    config_.enabled = enabled;
    if (rampSamples_) {
        enabled_.set(enabled, rampSamples_);
    }
}

void BreathGroove::setRevision(std::uint64_t revision) noexcept {
    if (revision_ != revision) {
        revision_ = revision;
        updateContext(ModulationFrame::neutral());
    }
}

void BreathGroove::updateContext(const ModulationFrame &f) noexcept {
    if (!rampSamples_) {
        return;
    }
    const bool validEnvelope = revision_ && f.revision == revision_ &&
                               (f.validFlags & ModulationFrame::ValidEnvelope) &&
                               std::isfinite(f.vocalEnvelope);
    target_ = validEnvelope ? std::clamp<double>(f.vocalEnvelope, 0, 1) : 0;
    gate_.set(target_ > 0, rampSamples_);
}

void BreathGroove::process(const float *inL, const float *inR, float *outL, float *outR,
                           std::size_t frames) noexcept {
    for (std::size_t i = 0; i < frames; ++i) {
        const double input[]{pcm(inL[i]), pcm(inR[i])};
        const double a = target_ > envelope_ ? attack_ : release_;
        envelope_ += (1 - a) * (target_ - envelope_);
        if (target_ == 0 && envelope_ < 1e-7) {
            envelope_ = 0;
        }
        const double amount = std::clamp(
            std::lerp(envelope_, gate_.tick() * (1 - envelope_), bellows_.tick()), 0.0, 1.0);
        const double enabled = enabled_.tick();
        duckDb_ = std::clamp(enabled * duck_.tick() * amount, 0.0, 2.5);
        const double gain = lookup(gains_, duckDb_ * ((gains_.size() - 1) / 2.5));
        const double depth = std::clamp(depth_.tick() * amount, 0.0, 1.0);
        const double high = maxHz_.tick();
        cutoff_ = std::lerp(high, minHz_.tick(), depth);
        const double pole =
            rampSamples_ ? lookup(poles_, std::max(0.0, cutoff_ - minCutoff) * poleScale_) : 0;
        filterMix_ = enabled * depth;
        float *const output[]{outL + i, outR + i};
        for (int ch = 0; ch < 2; ++ch) {
            auto &s = state_[ch];
            // Cascaded first-order direct-form recurrences (b1 = 0). Convex
            // updates remain bounded even with a time-varying pole.
            s[0] = quiet(std::lerp(input[ch], s[0], pole));
            s[1] = quiet(std::lerp(s[0], s[1], pole));
            *output[ch] = duckDb_ == 0 && filterMix_ == 0
                              ? static_cast<float>(input[ch])
                              : toPcm(gain * std::lerp(input[ch], s[1], filterMix_));
        }
    }
}
} // namespace dsp::m5
