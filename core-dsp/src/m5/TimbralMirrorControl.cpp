#include "dsp/m5/TimbralMirrorControl.h"

#include <algorithm>
#include <cmath>

namespace dsp::m5 {
namespace {

double finiteOr(double value, double fallback) noexcept {
    return std::isfinite(value) ? value : fallback;
}

double boundedGain(double db) noexcept { return std::clamp(finiteOr(db, 0.0), -4.0, 4.0); }

void writeLegacyOrder(double *out, BandGains gains) noexcept {
    if (!out)
        return;
    out[0] = gains.lowShelfDb;
    out[1] = gains.airDb;
    out[2] = gains.lowerMidDb;
    out[3] = gains.articulationDb;
}

} // namespace

TimbralMirrorControl::TimbralMirrorControl() : TimbralMirrorControl(TimbralMirrorControlConfig{}) {}
TimbralMirrorControl::TimbralMirrorControl(double sampleRate)
    : TimbralMirrorControl(TimbralMirrorControlConfig{.sampleRate = sampleRate}) {}
TimbralMirrorControl::TimbralMirrorControl(const TimbralMirrorControlConfig &cfg) {
    setConfig(cfg);
}

void TimbralMirrorControl::clampConfig() noexcept {
    const TimbralMirrorControlConfig defaults;
    cfg_.strength01 = std::clamp(finiteOr(cfg_.strength01, defaults.strength01), 0.0, 1.0);
    cfg_.lowShelfMaxDb = std::max(0.0, finiteOr(cfg_.lowShelfMaxDb, defaults.lowShelfMaxDb));
    cfg_.airMaxDb = std::max(0.0, finiteOr(cfg_.airMaxDb, defaults.airMaxDb));
    cfg_.lowerMidMaxCutDb =
        std::max(0.0, finiteOr(cfg_.lowerMidMaxCutDb, defaults.lowerMidMaxCutDb));
    cfg_.articulationMaxDb =
        std::max(0.0, finiteOr(cfg_.articulationMaxDb, defaults.articulationMaxDb));
    cfg_.smoothingMs = std::clamp(finiteOr(cfg_.smoothingMs, defaults.smoothingMs), 15.0, 30.0);
    if (!std::isfinite(cfg_.sampleRate) || cfg_.sampleRate <= 0.0)
        cfg_.sampleRate = defaults.sampleRate;
}

void TimbralMirrorControl::prepare(double sampleRate, std::size_t /*maxBlockFrames*/) noexcept {
    cfg_.sampleRate = sampleRate;
    clampConfig();
    recomputeCoeff();
}

void TimbralMirrorControl::clearTargets() noexcept {
    source_ = Source::None;
    requested_ = {};
}

void TimbralMirrorControl::reset() noexcept {
    clearTargets();
    gain_ = {};
}

void TimbralMirrorControl::setConfig(const TimbralMirrorControlConfig &cfg) noexcept {
    cfg_ = cfg;
    clampConfig();
    recomputeCoeff();
    refreshTargets();
}

void TimbralMirrorControl::setEnabled(bool enabled) noexcept { cfg_.enabled = enabled; }

void TimbralMirrorControl::setStrength(double strength) noexcept {
    cfg_.strength01 = std::clamp(finiteOr(strength, 1.0), 0.0, 1.0);
    refreshTargets();
}

void TimbralMirrorControl::setRevision(std::uint64_t revision) noexcept {
    if (revision_ != revision) {
        revision_ = revision;
        clearTargets();
    }
}

void TimbralMirrorControl::setControl(double balance, double activity) noexcept {
    updateTargets(balance, activity);
}

void TimbralMirrorControl::updateTargets(double balance, double activity) noexcept {
    source_ = Source::Features;
    balance_ = std::clamp(finiteOr(balance, 0.5), 0.0, 1.0);
    activity_ = std::isfinite(balance) ? std::clamp(finiteOr(activity, 0.0), 0.0, 1.0) : 0.0;
    refreshTargets();
}

void TimbralMirrorControl::setTargets(BandGains gains) noexcept {
    source_ = Source::Explicit;
    for (auto band : kTimbralBands)
        explicitGains_[band] = boundedGain(gains[band]);
    refreshTargets();
}

void TimbralMirrorControl::refreshTargets() noexcept {
    switch (source_) {
    case Source::None:
        return;
    case Source::Explicit:
        for (auto band : kTimbralBands)
            requested_[band] = cfg_.strength01 * explicitGains_[band];
        return;
    case Source::Features: {
        const double falsetto = balance_ * balance_ * (3.0 - 2.0 * balance_);
        const double strength = cfg_.strength01 * activity_;
        const double chestMix = strength * (1.0 - falsetto);
        const double falsettoMix = strength * falsetto;
        requested_ = {.lowShelfDb = boundedGain(falsettoMix * cfg_.lowShelfMaxDb),
                      .lowerMidDb = boundedGain(-chestMix * cfg_.lowerMidMaxCutDb),
                      .articulationDb = boundedGain(chestMix * cfg_.articulationMaxDb),
                      .airDb = boundedGain(falsettoMix * cfg_.airMaxDb)};
    }
    }
}

void TimbralMirrorControl::recomputeCoeff() noexcept {
    coeff_ = std::exp(std::log(0.05) / (cfg_.sampleRate * (cfg_.smoothingMs / 1000.0)));
}

double TimbralMirrorControl::tick() noexcept {
    const auto target = effectiveTargets();
    for (auto band : kTimbralBands) {
        auto &gain = gain_[band];
        const double requested = target[band];
        gain = coeff_ * gain + (1.0 - coeff_) * requested;
        if (std::fabs(gain - requested) < 1e-9)
            gain = requested;
    }
    return gain_.lowShelfDb;
}

void TimbralMirrorControl::process(std::size_t frames) noexcept {
    for (std::size_t i = 0; i < frames; ++i)
        tick();
}

void TimbralMirrorControl::getCurrentGains(double *out4) const noexcept {
    writeLegacyOrder(out4, gain_);
}

void TimbralMirrorControl::getTargetGains(double *out4) const noexcept {
    writeLegacyOrder(out4, effectiveTargets());
}

} // namespace dsp::m5
