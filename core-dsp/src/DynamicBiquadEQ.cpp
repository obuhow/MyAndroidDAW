#include "dsp/DynamicBiquadEQ.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

namespace dsp {

namespace {
inline void flushDenormal(float &v) noexcept {
    if (std::fabs(v) < 1e-20f) {
        v = 0.0f;
    }
}

inline bool sameBandConfig(const DynamicBandConfig &a, const DynamicBandConfig &b) noexcept {
    return a.frequencyHz == b.frequencyHz && a.q == b.q && a.thresholdDb == b.thresholdDb &&
           a.ratio == b.ratio && a.attackMs == b.attackMs && a.releaseMs == b.releaseMs &&
           a.depthDb == b.depthDb && a.reductionScale == b.reductionScale &&
           a.isActive == b.isActive;
}
inline bool sameBandConfigExceptReduction(const DynamicBandConfig &a,
                                          const DynamicBandConfig &b) noexcept {
    return a.frequencyHz == b.frequencyHz && a.q == b.q && a.thresholdDb == b.thresholdDb &&
           a.ratio == b.ratio && a.attackMs == b.attackMs && a.releaseMs == b.releaseMs &&
           a.isActive == b.isActive;
}
} // namespace

DynamicBiquadEQ::DynamicBiquadEQ() noexcept : DynamicBiquadEQ(48000, 2) {}

DynamicBiquadEQ::DynamicBiquadEQ(std::int32_t sampleRate, std::int32_t maxChannels) noexcept {
    setSampleRate(sampleRate);
    maxChannels_ = std::clamp(maxChannels, 1, static_cast<std::int32_t>(kMaxChannels));
    prepare(1024);
}

DynamicBiquadEQ::DynamicBiquadEQ(double sampleRate, int maxChannels) noexcept
    : DynamicBiquadEQ(sampleRate, maxChannels, 1024) {}

DynamicBiquadEQ::DynamicBiquadEQ(double sampleRate, int maxChannels,
                                 std::size_t scratchFrames) noexcept {
    setSampleRate(sampleRate);
    maxChannels_ = std::clamp(maxChannels, 1, static_cast<int>(kMaxChannels));
    if (scratchFrames != 0)
        prepare(scratchFrames);
}

void DynamicBiquadEQ::setSampleRate(std::int32_t sampleRate) noexcept {
    setSampleRate(static_cast<double>(sampleRate));
}

void DynamicBiquadEQ::setSampleRate(double sampleRate) noexcept {
    if (!std::isfinite(sampleRate) || sampleRate <= 0.0) {
        sampleRate = 48000.0;
    }
    sampleRate_ = sampleRate;
    for (std::size_t i = 0; i < numBands_; ++i) {
        configureBand(i);
    }
}

void DynamicBiquadEQ::prepare(std::size_t maxBlockFrames) noexcept {
    prepare(sampleRate_, maxBlockFrames);
}

void DynamicBiquadEQ::prepare(double sampleRate, std::size_t maxBlockFrames) noexcept {
    setSampleRate(sampleRate);
    if (maxBlockFrames == 0) {
        maxBlockFrames = 256;
    }
    tempBuffer_.assign(maxBlockFrames * static_cast<std::size_t>(maxChannels_), 0.0f);
    for (std::size_t i = 0; i < numBands_; ++i) {
        configureBand(i);
    }
}

void DynamicBiquadEQ::reset() noexcept {
    for (std::size_t b = 0; b < kMaxBands; ++b) {
        for (std::int32_t ch = 0; ch < maxChannels_; ++ch) {
            runtime_[b].detectors[static_cast<std::size_t>(ch)].reset();
            runtime_[b].eqs[static_cast<std::size_t>(ch)].reset();
        }
        runtime_[b].envelope.fill(0.0f);
        runtime_[b].lastDetectorDb.fill(std::numeric_limits<float>::quiet_NaN());
    }
}

void DynamicBiquadEQ::clampConfig(DynamicBandConfig &cfg) const noexcept {
    if (!std::isfinite(cfg.frequencyHz)) {
        cfg.frequencyHz = 1000.0f;
    }
    if (!std::isfinite(cfg.q) || cfg.q <= 0.0f) {
        cfg.q = 1.0f;
    }
    if (!std::isfinite(cfg.thresholdDb)) {
        cfg.thresholdDb = -20.0f;
    }
    if (!std::isfinite(cfg.ratio) || cfg.ratio <= 0.0f) {
        cfg.ratio = 2.0f;
    }
    if (!std::isfinite(cfg.attackMs) || cfg.attackMs <= 0.0f) {
        cfg.attackMs = 10.0f;
    }
    if (!std::isfinite(cfg.releaseMs) || cfg.releaseMs <= 0.0f) {
        cfg.releaseMs = 100.0f;
    }
    if (!std::isfinite(cfg.depthDb)) {
        cfg.depthDb = -6.0f;
    }
    if (!std::isfinite(cfg.reductionScale)) {
        cfg.reductionScale = 1.0f;
    }
    cfg.reductionScale = std::clamp(cfg.reductionScale, 0.0f, 2.0f);
    cfg.q = std::clamp(cfg.q, 0.1f, 20.0f);
    cfg.frequencyHz = std::clamp(cfg.frequencyHz, 10.0f, static_cast<float>(0.45 * sampleRate_));
}

void DynamicBiquadEQ::configureBand(std::size_t index) noexcept {
    if (index >= kMaxBands) {
        return;
    }
    DynamicBandConfig &cfg = bands_[index];
    clampConfig(cfg);
    BandRuntime &rt = runtime_[index];
    rt.lastDetectorDb.fill(std::numeric_limits<float>::quiet_NaN());

    const float attackMs = cfg.attackMs;
    const float releaseMs = cfg.releaseMs;
    const double sr = sampleRate_;
    rt.attackCoeff = 1.0f - std::exp(-1.0f / (attackMs * 0.001f * static_cast<float>(sr)));
    rt.releaseCoeff = 1.0f - std::exp(-1.0f / (releaseMs * 0.001f * static_cast<float>(sr)));
    if (!std::isfinite(rt.attackCoeff)) {
        rt.attackCoeff = 0.0f;
    }
    if (!std::isfinite(rt.releaseCoeff)) {
        rt.releaseCoeff = 0.0f;
    }
    rt.attackCoeff = std::clamp(rt.attackCoeff, 0.0f, 1.0f);
    rt.releaseCoeff = std::clamp(rt.releaseCoeff, 0.0f, 1.0f);

    for (std::int32_t ch = 0; ch < maxChannels_; ++ch) {
        const std::size_t ci = static_cast<std::size_t>(ch);
        rt.detectors[ci].configure(BiquadType::BandPass, sr, cfg.frequencyHz, cfg.q, 0.0);
        rt.eqs[ci].configure(BiquadType::Peaking, sr, cfg.frequencyHz, cfg.q, 0.0);
        rt.coefficientGainDb[ci] = 0.0f;
        rt.envelope[ci] = 0.0f;
    }
}

void DynamicBiquadEQ::setBands(const std::vector<DynamicBandConfig> &bands) noexcept {
    setBands(bands.data(), bands.size());
}

void DynamicBiquadEQ::setBands(const DynamicBandConfig *bands, std::size_t count) noexcept {
    numBands_ = 0;
    for (std::size_t i = 0; i < kMaxBands; ++i) {
        bands_[i] = DynamicBandConfig{};
        runtime_[i].envelope.fill(0.0f);
        runtime_[i].lastGainDb.fill(0.0f);
    }
    const std::size_t n = std::min(count, kMaxBands);
    for (std::size_t i = 0; i < n; ++i) {
        if (bands != nullptr) {
            bands_[i] = bands[i];
        }
        configureBand(i);
    }
    numBands_ = n;
}

void DynamicBiquadEQ::updateBands(const std::vector<DynamicBandConfig> &bands) noexcept {
    updateBands(bands.data(), bands.size());
}

void DynamicBiquadEQ::updateBands(const DynamicBandConfig *bands, std::size_t count) noexcept {
    const std::size_t n = std::min(count, kMaxBands);
    for (std::size_t i = 0; i < kMaxBands; ++i) {
        DynamicBandConfig cfg = (i < n && bands != nullptr) ? bands[i] : DynamicBandConfig{};
        clampConfig(cfg);
        if (i >= n) {
            // Unused slot: retire it without touching the live bands.
            if (!sameBandConfig(bands_[i], cfg)) {
                bands_[i] = cfg;
                runtime_[i].envelope.fill(0.0f);
                runtime_[i].lastGainDb.fill(0.0f);
                configureBand(i);
            }
            continue;
        }
        const bool wasPresent = i < numBands_;
        if (wasPresent && sameBandConfigExceptReduction(bands_[i], cfg)) {
            // Keep filter/detector/envelope state when only reduction controls change.
            bands_[i].depthDb = cfg.depthDb;
            bands_[i].reductionScale = cfg.reductionScale;
            continue;
        }
        if (cfg.isActive && (!wasPresent || !bands_[i].isActive)) {
            BandRuntime &rt = runtime_[i];
            for (std::size_t ch = 0; ch < static_cast<std::size_t>(maxChannels_); ++ch) {
                rt.detectors[ch].reset();
                rt.eqs[ch].reset();
            }
            rt.lastGainDb.fill(0.0f);
        }
        bands_[i] = cfg;
        configureBand(i); // resets only this band's runtime state
    }
    numBands_ = n;
}

void DynamicBiquadEQ::setBand(std::size_t index, const DynamicBandConfig &band) noexcept {
    if (index >= kMaxBands) {
        return;
    }
    for (std::size_t i = numBands_; i < index; ++i) {
        configureBand(i);
    }
    bands_[index] = band;
    configureBand(index);
    if (index >= numBands_) {
        numBands_ = index + 1;
    }
}

float DynamicBiquadEQ::processSample(std::int32_t ch, float sample) noexcept {
    if (!std::isfinite(sample)) {
        sample = 0.0f;
    }
    const float originalSample = sample;
    const std::size_t ci = static_cast<std::size_t>(ch);

    for (std::size_t b = 0; b < numBands_; ++b) {
        if (!bands_[b].isActive) {
            continue;
        }
        BandRuntime &rt = runtime_[b];
        const DynamicBandConfig &cfg = bands_[b];

        float detected = originalSample;
        rt.detectors[ci].processMonoInPlace(&detected, 1);
        float absDet = std::fabs(detected);
        flushDenormal(absDet);
        float env = rt.envelope[ci];
        if (absDet > env) {
            env += rt.attackCoeff * (absDet - env);
        } else {
            env += rt.releaseCoeff * (absDet - env);
        }
        flushDenormal(env);
        rt.envelope[ci] = env;

        float envDb = -120.0f;
        if (env > 1e-12f) {
            envDb = 20.0f * std::log10(env);
            if (!std::isfinite(envDb)) {
                envDb = -120.0f;
            }
        }
        rt.lastDetectorDb[ci] = envDb;
        const float overDb = envDb - cfg.thresholdDb;
        float gainDb = 0.0f;
        if (overDb > 0.0f) {
            gainDb = overDb * (1.0f / cfg.ratio - 1.0f);
            if (cfg.depthDb < 0.0f) {
                gainDb = std::max(gainDb, cfg.depthDb);
            }
            gainDb *= cfg.reductionScale;
            if (cfg.depthDb < 0.0f) {
                gainDb = std::max(gainDb, cfg.depthDb);
            }
        } else if (cfg.ratio < 1.0f) {
            gainDb = overDb * (1.0f / cfg.ratio - 1.0f);
            gainDb *= cfg.reductionScale;
            if (cfg.depthDb > 0.0f) {
                gainDb = std::min(gainDb, cfg.depthDb);
            }
        }
        if (!std::isfinite(gainDb)) {
            gainDb = 0.0f;
        }

        // Signed zeros produce identical peaking coefficients (pow(10, ±0) == 1).
        if (gainDb != rt.coefficientGainDb[ci]) {
            rt.eqs[ci].configure(BiquadType::Peaking, sampleRate_, cfg.frequencyHz, cfg.q, gainDb);
            rt.coefficientGainDb[ci] = gainDb;
        }
        rt.lastGainDb[ci] = gainDb;
        // Unity coefficients still ring with retained delay state. Advance that state
        // without sending its tail to the next band when this band is at zero scale.
        float filtered = sample;
        rt.eqs[ci].processMonoInPlace(&filtered, 1);
        if (cfg.reductionScale != 0.0f) {
            sample = filtered;
        }
    }
    return sample;
}

float DynamicBiquadEQ::lastBandReductionDb(std::size_t bandIndex) const noexcept {
    return lastBandReductionDb(bandIndex, 0);
}

float DynamicBiquadEQ::lastBandDetectorDb(std::size_t bandIndex,
                                          std::size_t channel) const noexcept {
    if (bandIndex >= numBands_ || channel >= static_cast<std::size_t>(maxChannels_) ||
        !bands_[bandIndex].isActive) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    return runtime_[bandIndex].lastDetectorDb[channel];
}

float DynamicBiquadEQ::lastBandReductionDb(std::size_t bandIndex,
                                           std::size_t channel) const noexcept {
    if (bandIndex >= numBands_ || channel >= static_cast<std::size_t>(maxChannels_)) {
        return 0.0f;
    }
    return runtime_[bandIndex].lastGainDb[channel];
}

void DynamicBiquadEQ::process(float **channelBuffers, std::size_t numChannels,
                              std::size_t frames) noexcept {
    if (channelBuffers == nullptr || frames == 0) {
        return;
    }
    const std::int32_t channels = std::min(static_cast<std::int32_t>(numChannels), maxChannels_);
    if (channels <= 0) {
        return;
    }

    for (std::size_t i = 0; i < frames; ++i) {
        for (std::int32_t ch = 0; ch < channels; ++ch) {
            if (channelBuffers[ch] == nullptr) {
                continue;
            }
            channelBuffers[ch][i] = processSample(ch, channelBuffers[ch][i]);
        }
    }
}

void DynamicBiquadEQ::processStereoInPlace(float *stereoInterleaved, std::size_t frames) noexcept {
    if (stereoInterleaved == nullptr || frames == 0) {
        return;
    }
    const std::int32_t channels = std::min(static_cast<std::int32_t>(2), maxChannels_);
    if (channels <= 0) {
        return;
    }
    for (std::size_t i = 0; i < frames; ++i) {
        for (std::int32_t ch = 0; ch < channels; ++ch) {
            float sample = stereoInterleaved[2 * i + static_cast<std::size_t>(ch)];
            stereoInterleaved[2 * i + static_cast<std::size_t>(ch)] = processSample(ch, sample);
        }
    }
}

void DynamicBiquadEQ::processMonoInPlace(float *mono, std::size_t frames) noexcept {
    if (mono == nullptr || frames == 0) {
        return;
    }
    for (std::size_t i = 0; i < frames; ++i) {
        mono[i] = processSample(0, mono[i]);
    }
}

void DynamicBiquadEQ::advance(const float *interleaved, std::size_t channels,
                              std::size_t frames) noexcept {
    const auto activeChannels = std::min(channels, static_cast<std::size_t>(maxChannels_));
    for (std::size_t f = 0; f < frames; ++f) {
        for (std::size_t ch = 0; ch < activeChannels; ++ch) {
            const float sample = interleaved != nullptr ? interleaved[f * channels + ch] : 0.0f;
            processSample(static_cast<std::int32_t>(ch), sample);
        }
    }
}

std::vector<float> DynamicBiquadEQ::getFrequencyResponse(std::size_t numPoints) const noexcept {
    std::vector<float> result;
    if (numPoints <= 0) {
        return result;
    }
    result.assign(static_cast<std::size_t>(numPoints), 0.0f);
    const double nyquist = sampleRate_ * 0.5;
    for (std::size_t i = 0; i < numPoints; ++i) {
        double freq =
            20.0 * std::pow(nyquist / 20.0,
                            static_cast<double>(i) /
                                static_cast<double>(std::max<std::size_t>(1, numPoints - 1)));
        if (freq < 10.0) {
            freq = 10.0;
        }
        if (freq > nyquist * 0.99) {
            freq = nyquist * 0.99;
        }
        double mag = 1.0;
        for (std::size_t b = 0; b < numBands_; ++b) {
            if (!bands_[b].isActive) {
                continue;
            }
            BiquadFilter f;
            f.configure(BiquadType::Peaking, sampleRate_, bands_[b].frequencyHz, bands_[b].q,
                        bands_[b].depthDb);
            mag *= f.magnitudeAt(freq, sampleRate_);
        }
        float db = 0.0f;
        if (mag > 0.0 && std::isfinite(mag)) {
            db = static_cast<float>(20.0 * std::log10(mag));
        }
        result[static_cast<std::size_t>(i)] = db;
    }
    return result;
}

} // namespace dsp
