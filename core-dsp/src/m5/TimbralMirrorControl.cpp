#include "dsp/m5/TimbralMirrorControl.h"

#include <cmath>
#include <cstddef>

namespace dsp::m5 {

namespace {
double clampd(double x, double lo, double hi) {
    if (x < lo)
        return lo;
    if (x > hi)
        return hi;
    return x;
}
double smoothstep(double a, double b, double x) {
    double t = clampd((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
} // namespace

TimbralMirrorControl::TimbralMirrorControl() : TimbralMirrorControl(TimbralMirrorControlConfig{}) {}
TimbralMirrorControl::TimbralMirrorControl(double sampleRate) {
    TimbralMirrorControlConfig cfg;
    cfg.sampleRate = sampleRate;
    *this = TimbralMirrorControl(cfg);
}
TimbralMirrorControl::TimbralMirrorControl(const TimbralMirrorControlConfig &cfg) : cfg_(cfg) {
    enabled_ = cfg_.enabled;
    strength_ = clampd(cfg_.strength01, 0.0, 1.0);
    clampConfig();
    recomputeCoeff();
    for (int i = 0; i < 4; ++i) {
        target_[i] = 0.0;
        gain_[i] = 0.0;
    }
}

void TimbralMirrorControl::clampConfig() noexcept {
    if (!std::isfinite(cfg_.strength01))
        cfg_.strength01 = 1.0;
    if (!std::isfinite(cfg_.lowShelfMaxDb))
        cfg_.lowShelfMaxDb = 3.0;
    if (!std::isfinite(cfg_.airMaxDb))
        cfg_.airMaxDb = 2.5;
    if (!std::isfinite(cfg_.lowerMidMaxCutDb))
        cfg_.lowerMidMaxCutDb = 3.5;
    if (!std::isfinite(cfg_.articulationMaxDb))
        cfg_.articulationMaxDb = 2.0;
    if (!std::isfinite(cfg_.smoothingMs))
        cfg_.smoothingMs = 15.0;
    if (cfg_.smoothingMs < 15.0)
        cfg_.smoothingMs = 15.0;
    if (cfg_.smoothingMs > 30.0)
        cfg_.smoothingMs = 30.0;
    if (cfg_.sampleRate <= 0 || !std::isfinite(cfg_.sampleRate))
        cfg_.sampleRate = 48000.0;
    strength_ = clampd(cfg_.strength01, 0.0, 1.0);
    // max magnitudes nonnegative
    if (cfg_.lowShelfMaxDb < 0)
        cfg_.lowShelfMaxDb = 0;
    if (cfg_.airMaxDb < 0)
        cfg_.airMaxDb = 0;
    if (cfg_.lowerMidMaxCutDb < 0)
        cfg_.lowerMidMaxCutDb = 0;
    if (cfg_.articulationMaxDb < 0)
        cfg_.articulationMaxDb = 0;
}

void TimbralMirrorControl::prepare(double sampleRate, std::size_t /*maxBlockFrames*/) noexcept {
    cfg_.sampleRate = sampleRate;
    clampConfig();
    recomputeCoeff();
}

void TimbralMirrorControl::reset() noexcept {
    for (int i = 0; i < 4; ++i) {
        target_[i] = 0.0;
        gain_[i] = 0.0;
    }
}

void TimbralMirrorControl::setConfig(const TimbralMirrorControlConfig &cfg) noexcept {
    cfg_ = cfg;
    enabled_ = cfg_.enabled;
    clampConfig();
    recomputeCoeff();
}

void TimbralMirrorControl::setEnabled(bool enabled) noexcept {
    enabled_ = enabled;
    if (!enabled_) {
        for (int i = 0; i < 4; ++i)
            target_[i] = 0.0;
    }
}

void TimbralMirrorControl::setStrength(double strength) noexcept {
    cfg_.strength01 = clampd(strength, 0.0, 1.0);
    strength_ = cfg_.strength01;
}

void TimbralMirrorControl::setControl(double balance, double activity) noexcept {
    updateTargets(balance, activity);
}

void TimbralMirrorControl::updateTargets(double balance, double activity) noexcept {
    balance = clampd(balance, 0.0, 1.0);
    activity = clampd(activity, 0.0, 1.0);
    double falsettoWeight = smoothstep(0.0, 1.0, balance);
    double chestWeight = 1.0 - falsettoWeight;
    double s = strength_ * activity;
    if (!enabled_ || strength_ <= 0.0 || activity <= 0.0)
        s = 0.0;

    double low = s * falsettoWeight * cfg_.lowShelfMaxDb;
    double air = s * falsettoWeight * cfg_.airMaxDb;
    double lowerMid = -s * chestWeight * cfg_.lowerMidMaxCutDb;
    double artic = s * chestWeight * cfg_.articulationMaxDb;

    // clamp to +-4
    low = clampd(low, -4.0, 4.0);
    air = clampd(air, -4.0, 4.0);
    lowerMid = clampd(lowerMid, -4.0, 4.0);
    artic = clampd(artic, -4.0, 4.0);

    if (!enabled_ || strength_ <= 0.0 || activity <= 0.0) {
        low = 0.0;
        air = 0.0;
        lowerMid = 0.0;
        artic = 0.0;
    }

    target_[0] = low;
    target_[1] = air;
    target_[2] = lowerMid;
    target_[3] = artic;
}

void TimbralMirrorControl::setTargets(double lowShelfDb, double airDb, double lowerMidDb,
                                      double articulationDb) noexcept {
    target_[0] = clampd(lowShelfDb, -4.0, 4.0);
    target_[1] = clampd(airDb, -4.0, 4.0);
    target_[2] = clampd(lowerMidDb, -4.0, 4.0);
    target_[3] = clampd(articulationDb, -4.0, 4.0);
    if (!enabled_)
        for (int i = 0; i < 4; ++i)
            target_[i] = 0.0;
}

void TimbralMirrorControl::recomputeCoeff() noexcept {
    double t95 = cfg_.smoothingMs / 1000.0;
    double fs = cfg_.sampleRate;
    coeff_ = std::exp(std::log(0.05) / (fs * t95));
    if (!std::isfinite(coeff_))
        coeff_ = 0.0;
}

void TimbralMirrorControl::snap() noexcept {
    for (int i = 0; i < 4; ++i) {
        if (std::fabs(gain_[i] - target_[i]) < 1e-9)
            gain_[i] = target_[i];
    }
}

double TimbralMirrorControl::tick() noexcept {
    for (int i = 0; i < 4; ++i) {
        gain_[i] = coeff_ * gain_[i] + (1.0 - coeff_) * target_[i];
    }
    snap();
    return gain_[0];
}

void TimbralMirrorControl::process(std::size_t frames) noexcept {
    for (std::size_t i = 0; i < frames; ++i)
        tick();
}

void TimbralMirrorControl::getCurrentGains(double *out4) const noexcept {
    if (!out4)
        return;
    for (int i = 0; i < 4; ++i)
        out4[i] = gain_[i];
}
void TimbralMirrorControl::getTargetGains(double *out4) const noexcept {
    if (!out4)
        return;
    for (int i = 0; i < 4; ++i)
        out4[i] = target_[i];
}

} // namespace dsp::m5
