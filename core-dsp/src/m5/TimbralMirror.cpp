#include "dsp/m5/TimbralMirror.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace dsp::m5 {
namespace {

constexpr std::size_t index(BandId band) noexcept { return static_cast<std::size_t>(band); }

double inRangeOr(double value, double lo, double hi, double fallback) noexcept {
    return value >= lo && value <= hi ? value : fallback;
}

double withAlias(double canonical, double legacy, double fallback) noexcept {
    return canonical == fallback ? legacy : canonical;
}

double flush(double value) noexcept { return std::fabs(value) < 1e-30 ? 0.0 : value; }

} // namespace

TimbralMirror::TimbralMirror() : TimbralMirror(TimbralMirrorConfig{}) {}
TimbralMirror::TimbralMirror(double sampleRate)
    : TimbralMirror(TimbralMirrorConfig{.sampleRate = sampleRate}) {}
TimbralMirror::TimbralMirror(const TimbralMirrorConfig &cfg) {
    setConfig(cfg);
    reset();
}

void TimbralMirror::rebuildCoeffsForBand(BandId band, double freq, double q) noexcept {
    const bool high = band == BandId::Air;
    const bool shelf = band == BandId::LowShelf || high;
    const double w0 = 2.0 * std::numbers::pi * freq / cfg_.sampleRate;
    const double cw = std::cos(w0);
    const double sw = std::sin(w0);
    const double alpha = shelf ? sw / std::sqrt(2.0) : sw / (2.0 * q);
    for (int e = 0; e < kTableSize; ++e) {
        const double gainDb = -4.0 + 0.05 * e;
        const double A = std::pow(10.0, gainDb / 40.0);
        double b0, b1, b2, a0, a1, a2;
        if (high) {
            const double beta = 2.0 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1.0) + (A - 1.0) * cw + beta);
            b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cw);
            b2 = A * ((A + 1.0) + (A - 1.0) * cw - beta);
            a0 = (A + 1.0) - (A - 1.0) * cw + beta;
            a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cw);
            a2 = (A + 1.0) - (A - 1.0) * cw - beta;
        } else if (shelf) {
            const double beta = 2.0 * std::sqrt(A) * alpha;
            b0 = A * ((A + 1.0) - (A - 1.0) * cw + beta);
            b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cw);
            b2 = A * ((A + 1.0) - (A - 1.0) * cw - beta);
            a0 = (A + 1.0) + (A - 1.0) * cw + beta;
            a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cw);
            a2 = (A + 1.0) + (A - 1.0) * cw - beta;
        } else {
            b0 = 1.0 + alpha * A;
            b1 = -2.0 * cw;
            b2 = 1.0 - alpha * A;
            a0 = 1.0 + alpha / A;
            a1 = -2.0 * cw;
            a2 = 1.0 - alpha / A;
        }
        // Keep RBJ's cancelling poles and zeros at 0 dB for a continuous table.
        tables_[index(band)][e] = {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
    }
}

void TimbralMirror::rebuildTables(const TimbralMirrorConfig &cfg) noexcept {
    const double upper = cfg_.sampleRate * 0.49;
    const auto frequency = [upper](double canonical, double legacy, double fallback) {
        return inRangeOr(withAlias(canonical, legacy, fallback), 1.0, upper,
                         std::min(fallback, upper));
    };
    rebuildCoeffsForBand(BandId::LowShelf, frequency(cfg.lowShelfFreqHz, cfg.deepLowHz, 100.0), 0);
    rebuildCoeffsForBand(BandId::LowerMid, frequency(cfg.lowerMidFreqHz, cfg.lowerMidHz, 320.0),
                         inRangeOr(cfg.lowerMidQ, 0.01, 100.0, 0.9));
    rebuildCoeffsForBand(BandId::Articulation,
                         frequency(cfg.articulationFreqHz, cfg.articulationHz, 2200.0),
                         inRangeOr(cfg.articulationQ, 0.01, 100.0, 0.9));
    rebuildCoeffsForBand(BandId::Air, frequency(cfg.airFreqHz, cfg.airHz, 7500.0), 0);
}

TimbralMirror::Coeffs TimbralMirror::coeffsAt(BandId band, double gainDb) const noexcept {
    const double bounded = std::isfinite(gainDb) ? std::clamp(gainDb, -4.0, 4.0) : 0.0;
    const double position = bounded * 20.0 + 80.0;
    const int lower = std::min(static_cast<int>(position), kTableSize - 2);
    const double fraction = position - lower;
    const auto &a = tables_[index(band)][lower];
    const auto &b = tables_[index(band)][lower + 1];
    return {a.b0 + (b.b0 - a.b0) * fraction, a.b1 + (b.b1 - a.b1) * fraction,
            a.b2 + (b.b2 - a.b2) * fraction, a.a1 + (b.a1 - a.a1) * fraction,
            a.a2 + (b.a2 - a.a2) * fraction};
}

void TimbralMirror::prepare(std::size_t maxBlockFrames) {
    prepare(cfg_.sampleRate, maxBlockFrames);
}

void TimbralMirror::prepare(double sampleRate, std::size_t maxBlockFrames) {
    auto cfg = cfg_;
    cfg.sampleRate = sampleRate;
    cfg.maxBlockFrames = maxBlockFrames;
    setConfig(cfg);
    reset();
}

void TimbralMirror::setConfig(const TimbralMirrorConfig &cfg) {
    const double phase = static_cast<double>(wetPosition_) / crossfadeSamples_;
    cfg_ = cfg;
    cfg_.sampleRate = inRangeOr(cfg.sampleRate, 8000.0, 384000.0, 48000.0);
    cfg_.maxBlockFrames =
        cfg.maxBlockFrames == 0 ? 4096 : std::min<std::size_t>(cfg.maxBlockFrames, 4096);
    cfg_.bypassCrossfadeMs = inRangeOr(cfg.bypassCrossfadeMs, 0.001, 1000.0, 20.0);
    crossfadeSamples_ = std::max<std::size_t>(
        1, static_cast<std::size_t>(std::round(cfg_.sampleRate * cfg_.bypassCrossfadeMs / 1000.0)));
    wetPosition_ = static_cast<std::size_t>(std::round(phase * crossfadeSamples_));
    control_.setConfig({
        .strength01 = cfg.strength01,
        .lowShelfMaxDb = withAlias(cfg.lowShelfMaxDb, cfg.deepLowMaxDb, 3.0),
        .airMaxDb = cfg.airMaxDb,
        .lowerMidMaxCutDb = cfg.lowerMidMaxCutDb,
        .articulationMaxDb = cfg.articulationMaxDb,
        .smoothingMs = cfg.smoothingMs,
        .sampleRate = cfg_.sampleRate,
    });
    rebuildTables(cfg_);
}

void TimbralMirror::reset() noexcept {
    for (auto &band : bands_)
        band = {};
    control_.reset();
    withdrawn_ = false;
    wetPosition_ = cfg_.enabled ? crossfadeSamples_ : 0;
}

void TimbralMirror::setEnabled(bool enabled) noexcept { cfg_.enabled = enabled; }

void TimbralMirror::withdrawTargets() noexcept {
    control_.clearTargets();
    withdrawn_ = true;
}

void TimbralMirror::setRevision(std::uint64_t revision) noexcept {
    if (revision != control_.revision()) {
        control_.setRevision(revision);
        withdrawn_ = true;
    }
}

void TimbralMirror::setGains(BandGains gains) noexcept {
    control_.setTargets(gains);
    withdrawn_ = false;
}

void TimbralMirror::setGains(double lowShelfDb, double airDb, double lowerMidDb,
                             double articulationDb) noexcept {
    setGains({.lowShelfDb = lowShelfDb,
              .lowerMidDb = lowerMidDb,
              .articulationDb = articulationDb,
              .airDb = airDb});
}

void TimbralMirror::importControl(const TimbralMirrorControl &control) noexcept {
    if (control.hasRequest() && control.revision() == control_.revision())
        setGains(control.effectiveTargets());
    else
        withdrawTargets();
}

double TimbralMirror::currentLowShelfDb() const noexcept { return control_.currentLowShelfDb(); }
double TimbralMirror::currentAirDb() const noexcept { return control_.currentAirDb(); }
double TimbralMirror::currentLowerMidDb() const noexcept { return control_.currentLowerMidDb(); }
double TimbralMirror::currentArticulationDb() const noexcept {
    return control_.currentArticulationDb();
}

double TimbralMirror::wetMix() const noexcept {
    const double phase = static_cast<double>(wetPosition_) / crossfadeSamples_;
    return phase * phase * (3.0 - 2.0 * phase);
}

double TimbralMirror::History::filter(double x, const Coeffs &c) noexcept {
    // DF-I written with y-x history so cancellation is exact at neutral once
    // the homogeneous tail naturally decays. Coefficient changes keep history.
    const double delta =
        (c.b0 - 1.0) * x + (c.b1 - c.a1) * x1 + (c.b2 - c.a2) * x2 - c.a1 * delta1 - c.a2 * delta2;
    x2 = x1;
    x1 = flush(x);
    delta2 = delta1;
    delta1 = flush(delta);
    return delta1 == 0.0 ? x : x + delta1;
}

void TimbralMirror::processSample(float &left, float &right) noexcept {
    control_.tick();
    if (cfg_.enabled && !withdrawn_)
        wetPosition_ += wetPosition_ < crossfadeSamples_;
    else
        wetPosition_ -= wetPosition_ > 0;

    double wetL = left;
    double wetR = right;
    const auto gains = control_.currentGains();
    for (auto band : kTimbralBands) {
        const auto coeffs = coeffsAt(band, gains[band]);
        auto &history = bands_[index(band)];
        wetL = history.left.filter(wetL, coeffs);
        wetR = history.right.filter(wetR, coeffs);
    }

    if (wetPosition_ == 0)
        return;
    if (wetPosition_ == crossfadeSamples_) {
        left = static_cast<float>(wetL);
        right = static_cast<float>(wetR);
        return;
    }
    const double mix = wetMix();
    if (wetL != left)
        left = static_cast<float>(left + mix * (wetL - left));
    if (wetR != right)
        right = static_cast<float>(right + mix * (wetR - right));
}

void TimbralMirror::render(float *left, float *right, std::size_t frames,
                           std::size_t stride) noexcept {
    if (!left || !right)
        return;
    for (std::size_t done = 0; done < frames;) {
        const auto chunk = std::min(cfg_.maxBlockFrames, frames - done);
        for (std::size_t i = 0; i < chunk; ++i) {
            const auto offset = stride * (done + i);
            processSample(left[offset], right[offset]);
        }
        done += chunk;
    }
}

void TimbralMirror::process(float *left, float *right, std::size_t frames) noexcept {
    render(left, right, frames, 1);
}

void TimbralMirror::process(float *left, float *right, std::size_t frames,
                            const TimbralMirrorControl &control) noexcept {
    if (!left || !right || frames == 0)
        return;
    importControl(control);
    render(left, right, frames, 1);
}

void TimbralMirror::process(float *left, float *right, std::size_t frames,
                            const TimbralFeatures &features) noexcept {
    if (!left || !right || frames == 0)
        return;
    if (features.revision == control_.revision()) {
        control_.updateTargets(features.balance, features.enabled ? features.activity : 0.0);
        withdrawn_ = false;
    } else {
        withdrawTargets();
    }
    render(left, right, frames, 1);
}

void TimbralMirror::processStereoInPlace(float *interleaved, std::size_t frames) noexcept {
    if (interleaved && frames != 0)
        render(interleaved, interleaved + 1, frames, 2);
}

void TimbralMirror::processStereoInPlace(float *interleaved, std::size_t frames,
                                         const TimbralMirrorControl &control) noexcept {
    if (!interleaved || frames == 0)
        return;
    importControl(control);
    render(interleaved, interleaved + 1, frames, 2);
}

void TimbralMirror::process(float **channels, std::size_t numChannels,
                            std::size_t frames) noexcept {
    if (channels && numChannels >= 2)
        render(channels[0], channels[1], frames, 1);
}

} // namespace dsp::m5
