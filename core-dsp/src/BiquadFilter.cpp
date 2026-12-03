#include "dsp/BiquadFilter.h"

#include <algorithm>
#include <cmath>

namespace dsp {

namespace {

// Zero out filter states that have decayed into the denormal range so the
// recursive path never stalls on long silent tails.
inline void flushDenormal(double &z) noexcept {
    if (std::abs(z) < 1e-20) {
        z = 0.0;
    }
}

// Non-finite input samples are treated as silence; the filter must never
// produce NaN or Inf.
inline double saneSample(float sample) noexcept {
    return std::isfinite(sample) ? static_cast<double>(sample) : 0.0;
}

} // namespace

void BiquadFilter::configure(BiquadType type, double sampleRate, double freqHz, double q,
                             double gainDb) noexcept {
    b0_ = 1.0;
    b1_ = 0.0;
    b2_ = 0.0;
    a1_ = 0.0;
    a2_ = 0.0;

    if (type == BiquadType::Bypass) {
        return;
    }

    if (!std::isfinite(sampleRate) || sampleRate <= 0.0) {
        sampleRate = 48000.0;
    }
    if (!std::isfinite(freqHz) || !std::isfinite(q) || !std::isfinite(gainDb)) {
        return;
    }

    freqHz = std::clamp(freqHz, 10.0, 0.45 * sampleRate);
    q = std::clamp(q, 0.1, 20.0);

    const double omega = 2.0 * 3.14159265358979323846 * freqHz / sampleRate;
    const double cosOmega = std::cos(omega);
    const double sinOmega = std::sin(omega);

    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a0 = 1.0;
    double a1 = 0.0;
    double a2 = 0.0;

    switch (type) {
    case BiquadType::HighPass: {
        const double alpha = sinOmega / (2.0 * q);
        b0 = (1.0 + cosOmega) / 2.0;
        b1 = -(1.0 + cosOmega);
        b2 = (1.0 + cosOmega) / 2.0;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosOmega;
        a2 = 1.0 - alpha;
        break;
    }
    case BiquadType::LowPass: {
        const double alpha = sinOmega / (2.0 * q);
        b0 = (1.0 - cosOmega) / 2.0;
        b1 = 1.0 - cosOmega;
        b2 = (1.0 - cosOmega) / 2.0;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosOmega;
        a2 = 1.0 - alpha;
        break;
    }
    case BiquadType::Peaking: {
        const double alpha = sinOmega / (2.0 * q);
        const double amp = std::pow(10.0, gainDb / 40.0);
        b0 = 1.0 + alpha * amp;
        b1 = -2.0 * cosOmega;
        b2 = 1.0 - alpha * amp;
        a0 = 1.0 + alpha / amp;
        a1 = -2.0 * cosOmega;
        a2 = 1.0 - alpha / amp;
        break;
    }
    case BiquadType::LowShelf: {
        const double amp = std::pow(10.0, gainDb / 40.0);
        const double sqrtAmp = std::sqrt(amp);
        const double alpha = sinOmega / 2.0 * std::sqrt(2.0); // shelf slope S = 1
        const double twoSqrtAmpAlpha = 2.0 * sqrtAmp * alpha;
        b0 = amp * ((amp + 1.0) - (amp - 1.0) * cosOmega + twoSqrtAmpAlpha);
        b1 = 2.0 * amp * ((amp - 1.0) - (amp + 1.0) * cosOmega);
        b2 = amp * ((amp + 1.0) - (amp - 1.0) * cosOmega - twoSqrtAmpAlpha);
        a0 = (amp + 1.0) + (amp - 1.0) * cosOmega + twoSqrtAmpAlpha;
        a1 = -2.0 * ((amp - 1.0) + (amp + 1.0) * cosOmega);
        a2 = (amp + 1.0) + (amp - 1.0) * cosOmega - twoSqrtAmpAlpha;
        break;
    }
    case BiquadType::HighShelf: {
        const double amp = std::pow(10.0, gainDb / 40.0);
        const double sqrtAmp = std::sqrt(amp);
        const double alpha = sinOmega / 2.0 * std::sqrt(2.0); // shelf slope S = 1
        const double twoSqrtAmpAlpha = 2.0 * sqrtAmp * alpha;
        b0 = amp * ((amp + 1.0) + (amp - 1.0) * cosOmega + twoSqrtAmpAlpha);
        b1 = -2.0 * amp * ((amp - 1.0) + (amp + 1.0) * cosOmega);
        b2 = amp * ((amp + 1.0) + (amp - 1.0) * cosOmega - twoSqrtAmpAlpha);
        a0 = (amp + 1.0) - (amp - 1.0) * cosOmega + twoSqrtAmpAlpha;
        a1 = 2.0 * ((amp - 1.0) - (amp + 1.0) * cosOmega);
        a2 = (amp + 1.0) - (amp - 1.0) * cosOmega - twoSqrtAmpAlpha;
        break;
    }
    case BiquadType::BandPass: {
        const double alpha = sinOmega / (2.0 * q);
        b0 = alpha;
        b1 = 0.0;
        b2 = -alpha;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosOmega;
        a2 = 1.0 - alpha;
        break;
    }
    case BiquadType::Bypass:
        break;
    }

    b0_ = b0 / a0;
    b1_ = b1 / a0;
    b2_ = b2 / a0;
    a1_ = a1 / a0;
    a2_ = a2 / a0;
}

void BiquadFilter::reset() noexcept {
    z1Left_ = 0.0;
    z2Left_ = 0.0;
    z1Right_ = 0.0;
    z2Right_ = 0.0;
    z1Mono_ = 0.0;
    z2Mono_ = 0.0;
}

void BiquadFilter::processStereoInPlace(float *stereoInterleaved, std::size_t numFrames) noexcept {
    if (stereoInterleaved == nullptr) {
        return;
    }

    const double b0 = b0_;
    const double b1 = b1_;
    const double b2 = b2_;
    const double a1 = a1_;
    const double a2 = a2_;

    double z1L = z1Left_;
    double z2L = z2Left_;
    double z1R = z1Right_;
    double z2R = z2Right_;

    for (std::size_t frame = 0; frame < numFrames; ++frame) {
        const double inL = saneSample(stereoInterleaved[2 * frame]);
        const double inR = saneSample(stereoInterleaved[2 * frame + 1]);

        const double outL = b0 * inL + z1L;
        z1L = b1 * inL - a1 * outL + z2L;
        z2L = b2 * inL - a2 * outL;
        flushDenormal(z1L);
        flushDenormal(z2L);

        const double outR = b0 * inR + z1R;
        z1R = b1 * inR - a1 * outR + z2R;
        z2R = b2 * inR - a2 * outR;
        flushDenormal(z1R);
        flushDenormal(z2R);

        stereoInterleaved[2 * frame] = static_cast<float>(outL);
        stereoInterleaved[2 * frame + 1] = static_cast<float>(outR);
    }

    z1Left_ = z1L;
    z2Left_ = z2L;
    z1Right_ = z1R;
    z2Right_ = z2R;
}

void BiquadFilter::processMonoInPlace(float *mono, std::size_t numFrames) noexcept {
    if (mono == nullptr) {
        return;
    }

    const double b0 = b0_;
    const double b1 = b1_;
    const double b2 = b2_;
    const double a1 = a1_;
    const double a2 = a2_;

    double z1 = z1Mono_;
    double z2 = z2Mono_;

    for (std::size_t i = 0; i < numFrames; ++i) {
        const double in = saneSample(mono[i]);

        const double out = b0 * in + z1;
        z1 = b1 * in - a1 * out + z2;
        z2 = b2 * in - a2 * out;
        flushDenormal(z1);
        flushDenormal(z2);

        mono[i] = static_cast<float>(out);
    }

    z1Mono_ = z1;
    z2Mono_ = z2;
}

double BiquadFilter::magnitudeAt(double freqHz, double sampleRate) const noexcept {
    if (!std::isfinite(freqHz) || !std::isfinite(sampleRate) || freqHz < 0.0 || sampleRate <= 0.0) {
        return 1.0;
    }

    const double omega = 2.0 * 3.14159265358979323846 * freqHz / sampleRate;
    const double cosOmega = std::cos(omega);
    const double sinOmega = std::sin(omega);
    const double cosTwoOmega = std::cos(2.0 * omega);
    const double sinTwoOmega = std::sin(2.0 * omega);

    // H(z) = (b0 + b1 z^-1 + b2 z^-2) / (1 + a1 z^-1 + a2 z^-2), z = e^{jw}.
    const double numReal = b0_ + b1_ * cosOmega + b2_ * cosTwoOmega;
    const double numImag = -(b1_ * sinOmega + b2_ * sinTwoOmega);
    const double denReal = 1.0 + a1_ * cosOmega + a2_ * cosTwoOmega;
    const double denImag = -(a1_ * sinOmega + a2_ * sinTwoOmega);

    const double numMagnitude = numReal * numReal + numImag * numImag;
    const double denMagnitude = denReal * denReal + denImag * denImag;
    if (denMagnitude <= 1e-30) {
        // A zero denominator with a zero numerator is a true zero (e.g. DC
        // stop of a high-pass or band-pass section); otherwise fall back to
        // the neutral gain to avoid a bogus infinite response.
        return (numMagnitude <= 1e-30) ? 0.0 : 1.0;
    }

    return std::sqrt(numMagnitude / denMagnitude);
}

} // namespace dsp
