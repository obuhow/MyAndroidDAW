#include "dsp/m5/TimbralMirror.h"

#include <algorithm>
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
} // namespace

TimbralMirror::TimbralMirror() : TimbralMirror(TimbralMirrorConfig{}) {}
TimbralMirror::TimbralMirror(double sampleRate) {
    TimbralMirrorConfig cfg;
    cfg.sampleRate = sampleRate;
    *this = TimbralMirror(cfg);
}
TimbralMirror::TimbralMirror(const TimbralMirrorConfig &cfg) : cfg_(cfg), internalControl_() {
    // sync config fields
    cfg_.lowShelfFreqHz = cfg_.deepLowHz;
    cfg_.airFreqHz = cfg_.airHz;
    cfg_.lowerMidFreqHz = cfg_.lowerMidHz;
    cfg_.articulationFreqHz = cfg_.articulationHz;
    enabled_ = cfg_.enabled;
    maxBlock_ = cfg_.maxBlockFrames > 0 ? cfg_.maxBlockFrames : 4096;
    if (maxBlock_ < 1)
        maxBlock_ = 4096;
    freq_[0] = cfg_.lowShelfFreqHz;
    freq_[1] = cfg_.lowerMidFreqHz;
    freq_[2] = cfg_.articulationFreqHz;
    freq_[3] = cfg_.airFreqHz;
    q_[1] = cfg_.lowerMidQ;
    q_[2] = cfg_.articulationQ;
    smoothCoeff_ = 0.0; // will set
    // smoothing coeff
    double t95 = cfg_.smoothingMs / 1000.0;
    if (t95 < 0.015)
        t95 = 0.015;
    if (t95 > 0.030)
        t95 = 0.030;
    double fs = cfg_.sampleRate;
    if (fs <= 0)
        fs = 48000.0;
    smoothCoeff_ = std::exp(std::log(0.05) / (fs * t95));
    // bypass coeff 20ms
    double t20 = cfg_.bypassCrossfadeMs / 1000.0;
    if (t20 <= 0)
        t20 = 0.020;
    bypassCoeff_ = std::exp(-1.0 / (fs * t20));
    bypassBlend_ = enabled_ ? 1.0 : 0.0;
    bypassTarget_ = enabled_ ? 1.0 : 0.0;
    rebuildTables();
    internalControl_.prepare(fs, maxBlock_);
    TimbralMirrorControlConfig icfg;
    icfg.enabled = cfg_.enabled;
    icfg.strength01 = cfg_.strength01;
    icfg.lowShelfMaxDb = cfg_.lowShelfMaxDb;
    icfg.airMaxDb = cfg_.airMaxDb;
    icfg.lowerMidMaxCutDb = cfg_.lowerMidMaxCutDb;
    icfg.articulationMaxDb = cfg_.articulationMaxDb;
    icfg.smoothingMs = cfg_.smoothingMs;
    icfg.sampleRate = fs;
    internalControl_.setConfig(icfg);
}

void TimbralMirror::rebuildCoeffsForBand(int band, double freq, double q, bool shelf,
                                         bool high) noexcept {
    double fs = cfg_.sampleRate;
    if (fs <= 0)
        fs = 48000.0;
    for (int e = 0; e < kTableSize; ++e) {
        double gainDb = -4.0 + 0.05 * e;
        Coeffs c;
        if (std::fabs(gainDb) < 1e-12) {
            c.b0 = 1.0;
            c.b1 = 0.0;
            c.b2 = 0.0;
            c.a1 = 0.0;
            c.a2 = 0.0;
            tables_[band][e] = c;
            continue;
        }
        double A = std::pow(10.0, gainDb / 40.0);
        double w0 = 2.0 * 3.14159265358979323846 * freq / fs;
        double cosw = std::cos(w0);
        double sinw = std::sin(w0);
        double alpha = 0.0;
        if (shelf) {
            double S = 1.0;
            alpha = (sinw / 2.0) * std::sqrt((A + 1.0 / A) * (1.0 / S - 1.0) + 2.0);
        } else {
            alpha = sinw / (2.0 * q);
        }
        double b0, b1, b2, a0, a1, a2;
        if (shelf) {
            if (!high) {
                // low shelf
                b0 = A * ((A + 1.0) - (A - 1.0) * cosw + 2.0 * std::sqrt(A) * alpha);
                b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cosw);
                b2 = A * ((A + 1.0) - (A - 1.0) * cosw - 2.0 * std::sqrt(A) * alpha);
                a0 = (A + 1.0) + (A - 1.0) * cosw + 2.0 * std::sqrt(A) * alpha;
                a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cosw);
                a2 = (A + 1.0) + (A - 1.0) * cosw - 2.0 * std::sqrt(A) * alpha;
            } else {
                // high shelf
                b0 = A * ((A + 1.0) + (A - 1.0) * cosw + 2.0 * std::sqrt(A) * alpha);
                b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cosw);
                b2 = A * ((A + 1.0) + (A - 1.0) * cosw - 2.0 * std::sqrt(A) * alpha);
                a0 = (A + 1.0) - (A - 1.0) * cosw + 2.0 * std::sqrt(A) * alpha;
                a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cosw);
                a2 = (A + 1.0) - (A - 1.0) * cosw - 2.0 * std::sqrt(A) * alpha;
            }
        } else {
            // peaking
            b0 = 1.0 + alpha * A;
            b1 = -2.0 * cosw;
            b2 = 1.0 - alpha * A;
            a0 = 1.0 + alpha / A;
            a1 = -2.0 * cosw;
            a2 = 1.0 - alpha / A;
        }
        c.b0 = b0 / a0;
        c.b1 = b1 / a0;
        c.b2 = b2 / a0;
        c.a1 = a1 / a0;
        c.a2 = a2 / a0;
        tables_[band][e] = c;
    }
}

void TimbralMirror::rebuildTables() noexcept {
    rebuildCoeffsForBand(0, freq_[0], 0.0, true, false);
    rebuildCoeffsForBand(1, freq_[1], q_[1], false, false);
    rebuildCoeffsForBand(2, freq_[2], q_[2], false, false);
    rebuildCoeffsForBand(3, freq_[3], 0.0, true, true);
    tablesReady_ = true;
}

TimbralMirror::Coeffs TimbralMirror::coeffsAt(int band, double gainDb) const noexcept {
    if (std::fabs(gainDb) < 1e-9) {
        Coeffs c;
        c.b0 = 1;
        c.b1 = 0;
        c.b2 = 0;
        c.a1 = 0;
        c.a2 = 0;
        return c;
    }
    gainDb = clampd(gainDb, -4.0, 4.0);
    double pos = (gainDb + 4.0) / 0.05;
    int i0 = static_cast<int>(std::floor(pos));
    if (i0 < 0)
        i0 = 0;
    if (i0 > kTableSize - 2)
        i0 = kTableSize - 2;
    int i1 = i0 + 1;
    double frac = pos - i0;
    const Coeffs &a = tables_[band][i0];
    const Coeffs &b = tables_[band][i1];
    Coeffs c;
    c.b0 = a.b0 + (b.b0 - a.b0) * frac;
    c.b1 = a.b1 + (b.b1 - a.b1) * frac;
    c.b2 = a.b2 + (b.b2 - a.b2) * frac;
    c.a1 = a.a1 + (b.a1 - a.a1) * frac;
    c.a2 = a.a2 + (b.a2 - a.a2) * frac;
    return c;
}

void TimbralMirror::prepare(std::size_t maxBlockFrames) {
    prepare(cfg_.sampleRate, maxBlockFrames);
}
void TimbralMirror::prepare(double sampleRate, std::size_t maxBlockFrames) {
    cfg_.sampleRate = sampleRate;
    if (cfg_.sampleRate <= 0)
        cfg_.sampleRate = 48000.0;
    maxBlock_ = maxBlockFrames > 0 ? maxBlockFrames : 4096;
    internalControl_.prepare(cfg_.sampleRate, maxBlock_);
    rebuildTables();
    reset();
}

void TimbralMirror::reset() noexcept {
    for (int b = 0; b < 4; ++b) {
        bands_[b].z1L = bands_[b].z2L = bands_[b].z1R = bands_[b].z2R = 0.0;
    }
    for (int i = 0; i < 4; ++i) {
        gain_[i] = 0.0;
        target_[i] = 0.0;
    }
    bypassBlend_ = enabled_ ? 1.0 : 0.0;
    bypassTarget_ = enabled_ ? 1.0 : 0.0;
    internalControl_.reset();
}

void TimbralMirror::setConfig(const TimbralMirrorConfig &cfg) {
    cfg_ = cfg;
    cfg_.lowShelfFreqHz = cfg_.deepLowHz;
    cfg_.airFreqHz = cfg_.airHz;
    cfg_.lowerMidFreqHz = cfg_.lowerMidHz;
    cfg_.articulationFreqHz = cfg_.articulationHz;
    enabled_ = cfg_.enabled;
    freq_[0] = cfg_.lowShelfFreqHz;
    freq_[1] = cfg_.lowerMidFreqHz;
    freq_[2] = cfg_.articulationFreqHz;
    freq_[3] = cfg_.airFreqHz;
    q_[1] = cfg_.lowerMidQ;
    q_[2] = cfg_.articulationQ;
    maxBlock_ = cfg_.maxBlockFrames > 0 ? cfg_.maxBlockFrames : maxBlock_;
    double t95 = cfg_.smoothingMs / 1000.0;
    if (t95 < 0.015)
        t95 = 0.015;
    if (t95 > 0.030)
        t95 = 0.030;
    smoothCoeff_ = std::exp(std::log(0.05) / (cfg_.sampleRate * t95));
    rebuildTables();
    TimbralMirrorControlConfig icfg;
    icfg.enabled = cfg_.enabled;
    icfg.strength01 = cfg_.strength01;
    icfg.lowShelfMaxDb = cfg_.lowShelfMaxDb;
    icfg.airMaxDb = cfg_.airMaxDb;
    icfg.lowerMidMaxCutDb = cfg_.lowerMidMaxCutDb;
    icfg.articulationMaxDb = cfg_.articulationMaxDb;
    icfg.smoothingMs = cfg_.smoothingMs;
    icfg.sampleRate = cfg_.sampleRate;
    internalControl_.setConfig(icfg);
}

void TimbralMirror::setEnabled(bool enabled) noexcept {
    enabled_ = enabled;
    bypassTarget_ = enabled ? 1.0 : 0.0;
    internalControl_.setEnabled(enabled);
}

void TimbralMirror::setGains(double lowShelfDb, double airDb, double lowerMidDb,
                             double articulationDb) noexcept {
    target_[0] = clampd(lowShelfDb, -4.0, 4.0);
    target_[1] = clampd(airDb, -4.0, 4.0);
    target_[2] = clampd(lowerMidDb, -4.0, 4.0);
    target_[3] = clampd(articulationDb, -4.0, 4.0);
    internalControl_.setTargets(target_[0], target_[1], target_[2], target_[3]);
}

double TimbralMirror::currentLowShelfDb() const noexcept { return gain_[0]; }
double TimbralMirror::currentAirDb() const noexcept { return gain_[1]; }
double TimbralMirror::currentLowerMidDb() const noexcept { return gain_[2]; }
double TimbralMirror::currentArticulationDb() const noexcept { return gain_[3]; }

void TimbralMirror::process(float *left, float *right, std::size_t frames) noexcept {
    // use internal control: advance smoothing and get gains
    process(left, right, frames, internalControl_);
}

void TimbralMirror::process(float *left, float *right, std::size_t frames,
                            const TimbralMirrorControl &control) noexcept {
    if (!left || !right || frames == 0)
        return;
    // We need control's gains. We'll tick control per sample.
    // But control is const ref; cannot tick. Instead use its current gains without ticking.
    // To advance, caller must tick control separately. We'll read current gains per sample (static
    // if no tick). However for smoothing test, TimbralMirror's own smoothing should advance. We'll
    // advance internal gain_ toward target_ using smoothCoeff_, and if external control provided,
    // override targets from control's current targets? Strategy: if external control, set target_
    // from control target gains, then smooth internally. This keeps EQ smoothing. Control smoothing
    // is separate; okay.
    for (std::size_t i = 0; i < frames; ++i) {
        // update targets from control (current target)
        target_[0] = control.targetLowShelfDb();
        target_[1] = control.targetAirDb();
        target_[2] = control.targetLowerMidDb();
        target_[3] = control.targetArticulationDb();
        // smooth
        for (int b = 0; b < 4; ++b) {
            gain_[b] = smoothCoeff_ * gain_[b] + (1.0 - smoothCoeff_) * target_[b];
            if (std::fabs(gain_[b] - target_[b]) < 1e-9)
                gain_[b] = target_[b];
        }
        // bypass blend
        bypassBlend_ = bypassCoeff_ * bypassBlend_ + (1.0 - bypassCoeff_) * bypassTarget_;
        if (std::fabs(bypassBlend_ - bypassTarget_) < 1e-9)
            bypassBlend_ = bypassTarget_;

        double xl = left[i];
        double xr = right[i];
        double dryL = xl, dryR = xr;

        // all gains zero?
        bool allZero = (std::fabs(gain_[0]) < 1e-9 && std::fabs(gain_[1]) < 1e-9 &&
                        std::fabs(gain_[2]) < 1e-9 && std::fabs(gain_[3]) < 1e-9);

        double filtL = xl, filtR = xr;
        if (!allZero) {
            // cascade
            Coeffs c[4];
            for (int b = 0; b < 4; ++b)
                c[b] = coeffsAt(b, gain_[b]);
            for (int b = 0; b < 4; ++b) {
                const Coeffs &cc = c[b];
                BandState &st = bands_[b];
                // L
                double yL = cc.b0 * xl + st.z1L;
                double nz1L = cc.b1 * xl + st.z2L - cc.a1 * yL;
                double nz2L = cc.b2 * xl - cc.a2 * yL;
                st.z1L = nz1L;
                st.z2L = nz2L;
                // R
                double yR = cc.b0 * xr + st.z1R;
                double nz1R = cc.b1 * xr + st.z2R - cc.a1 * yR;
                double nz2R = cc.b2 * xr - cc.a2 * yR;
                st.z1R = nz1R;
                st.z2R = nz2R;
                xl = yL;
                xr = yR;
            }
            filtL = xl;
            filtR = xr;
        } else {
            // shadow state update with identity? Keep state unchanged (freeze) to avoid drift.
            // But to maintain state for future, maybe run identity coeffs:
            // identity: y=x, state persists. We'll leave state as is (no change).
            filtL = dryL;
            filtR = dryR;
        }

        // denormal flush
        for (int b = 0; b < 4; ++b) {
            if (std::fabs(bands_[b].z1L) < 1e-30)
                bands_[b].z1L = 0.0;
            if (std::fabs(bands_[b].z2L) < 1e-30)
                bands_[b].z2L = 0.0;
            if (std::fabs(bands_[b].z1R) < 1e-30)
                bands_[b].z1R = 0.0;
            if (std::fabs(bands_[b].z2R) < 1e-30)
                bands_[b].z2R = 0.0;
        }

        double outL = dryL * (1.0 - bypassBlend_) + filtL * bypassBlend_;
        double outR = dryR * (1.0 - bypassBlend_) + filtR * bypassBlend_;
        // if fully bypassed, exact dry
        if (bypassBlend_ <= 0.0) {
            outL = dryL;
            outR = dryR;
        }
        // if all zero and enabled, exact dry
        if (allZero && bypassBlend_ >= 1.0) {
            outL = dryL;
            outR = dryR;
        }

        left[i] = static_cast<float>(outL);
        right[i] = static_cast<float>(outR);
    }
}

void TimbralMirror::process(float *left, float *right, std::size_t frames,
                            const TimbralFeatures &features) noexcept {
    TimbralMirrorControl ctrl;
    ctrl.prepare(cfg_.sampleRate, frames > 0 ? frames : 1);
    ctrl.setEnabled(features.enabled);
    ctrl.updateTargets(features.balance, features.activity);
    // advance smoothing roughly
    process(left, right, frames, ctrl);
}

void TimbralMirror::processStereoInPlace(float *interleaved, std::size_t frames) noexcept {
    processStereoInPlace(interleaved, frames, internalControl_);
}
void TimbralMirror::processStereoInPlace(float *interleaved, std::size_t frames,
                                         const TimbralMirrorControl &control) noexcept {
    if (!interleaved || frames == 0)
        return;
    // deinterleave to temp? Need avoid alloc. We can process in place by extracting? We'll use two
    // pointers into same buffer with stride 2 manually. Simpler: create stack? frames up to 4096,
    // can't stack large maybe okay but 4096*2 floats=32KB, stack okay. But RT safety? VLA not. Use
    // static thread_local? We'll process sample pairs using a scalar approach with separate state?
    // Our process requires separate arrays. We'll allocate? Not allowed in process. Use a fixed
    // small chunk loop. Approach: maintain left/right in two heap? no. Instead implement inline
    // biquad per sample on interleaved buffer reading/writing with temp variables, duplicating
    // logic. To avoid duplication, call process on temporary stack arrays of chunk size.
    constexpr std::size_t CHUNK = 256;
    float lbuf[CHUNK], rbuf[CHUNK];
    std::size_t done = 0;
    while (done < frames) {
        std::size_t n = std::min(CHUNK, frames - done);
        for (std::size_t i = 0; i < n; ++i) {
            lbuf[i] = interleaved[(done + i) * 2];
            rbuf[i] = interleaved[(done + i) * 2 + 1];
        }
        process(lbuf, rbuf, n, control);
        for (std::size_t i = 0; i < n; ++i) {
            interleaved[(done + i) * 2] = lbuf[i];
            interleaved[(done + i) * 2 + 1] = rbuf[i];
        }
        done += n;
    }
}

void TimbralMirror::process(float **channels, std::size_t numChannels,
                            std::size_t frames) noexcept {
    if (!channels || numChannels < 2 || frames == 0)
        return;
    process(channels[0], channels[1], frames);
}

} // namespace dsp::m5
