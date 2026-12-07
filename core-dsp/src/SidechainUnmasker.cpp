#include "dsp/SidechainUnmasker.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dsp {

namespace {
inline void flushDenormal(float &v) noexcept {
    if (std::fabs(v) < 1e-20f) {
        v = 0.0f;
    }
}

inline float clampf(float v, float lo, float hi) noexcept {
    if (!std::isfinite(v)) {
        return lo;
    }
    return std::clamp(v, lo, hi);
}

inline bool sameStaticConfig(const StaticCarveBand &a, const StaticCarveBand &b) noexcept {
    return a.frequencyHz == b.frequencyHz && a.gainDb == b.gainDb && a.q == b.q &&
           a.isActive == b.isActive;
}

inline bool sameSidechainConfig(const SidechainBandConfig &a,
                                const SidechainBandConfig &b) noexcept {
    return a.frequencyHz == b.frequencyHz && a.q == b.q && a.thresholdDb == b.thresholdDb &&
           a.ratio == b.ratio && a.attackMs == b.attackMs && a.releaseMs == b.releaseMs &&
           a.maxReductionDb == b.maxReductionDb && a.reductionScale == b.reductionScale &&
           a.isActive == b.isActive;
}
inline bool sameSidechainConfigExceptMaxReduction(const SidechainBandConfig &a,
                                                  const SidechainBandConfig &b) noexcept {
    return a.frequencyHz == b.frequencyHz && a.q == b.q && a.thresholdDb == b.thresholdDb &&
           a.ratio == b.ratio && a.attackMs == b.attackMs && a.releaseMs == b.releaseMs &&
           a.isActive == b.isActive;
}

} // namespace

void SidechainUnmasker::clampStatic(StaticCarveBand &band) const noexcept {
    band.frequencyHz = clampf(band.frequencyHz, 200.0f, 8000.0f);
    band.gainDb = clampf(band.gainDb, -12.0f, 0.0f);
    band.q = clampf(band.q, 0.5f, 10.0f);
}

void SidechainUnmasker::clampSidechain(SidechainBandConfig &cfg) const noexcept {
    cfg.frequencyHz = clampf(cfg.frequencyHz, 200.0f, 8000.0f);
    cfg.q = clampf(cfg.q, 0.5f, 10.0f);
    cfg.thresholdDb = clampf(cfg.thresholdDb, -60.0f, 0.0f);
    cfg.ratio = clampf(cfg.ratio, 1.0f, 20.0f);
    cfg.attackMs = clampf(cfg.attackMs, 0.5f, 200.0f);
    cfg.releaseMs = clampf(cfg.releaseMs, 5.0f, 1000.0f);
    cfg.maxReductionDb = clampf(cfg.maxReductionDb, -18.0f, 0.0f);
    cfg.reductionScale =
        std::isfinite(cfg.reductionScale) ? std::clamp(cfg.reductionScale, 0.0f, 2.0f) : 1.0f;
}

void SidechainUnmasker::prepare(double sampleRate) noexcept {
    if (!std::isfinite(sampleRate) || sampleRate <= 0.0) {
        sampleRate = 48000.0;
    }
    sampleRate_ = sampleRate;
    reset();
}

void SidechainUnmasker::reset() noexcept {
    for (std::size_t i = 0; i < kMaxBands; ++i) {
        staticRuntime_[i].carveFilter.reset();
        staticRuntime_[i].sideFilter.reset();
        staticRuntime_[i].envelope = 0.0f;
        staticRuntime_[i].lastReductionDb = 0.0f;
        staticRuntime_[i].updateCounter = 0;

        sideRuntime_[i].carveFilter.reset();
        sideRuntime_[i].sideFilter.reset();
        sideRuntime_[i].envelope = 0.0f;
        sideRuntime_[i].lastDetectorDb = std::numeric_limits<float>::quiet_NaN();
        sideRuntime_[i].lastReductionDb = 0.0f;
        sideRuntime_[i].updateCounter = 0;
    }
}

void SidechainUnmasker::setMode(UnmaskingMode mode) noexcept {
    if (mode_ == mode) {
        return; // configuration unchanged: keep detector state across blocks
    }
    mode_ = mode;
    reset();
}

UnmaskingMode SidechainUnmasker::mode() const noexcept { return mode_; }

void SidechainUnmasker::setStaticBands(const StaticCarveBand *bands, std::size_t count) noexcept {
    staticCount_ = 0;
    for (std::size_t i = 0; i < kMaxBands; ++i) {
        staticBands_[i] = StaticCarveBand{};
        staticRuntime_[i].carveFilter.reset();
        staticRuntime_[i].lastAppliedDb = 0.0f;
    }
    const std::size_t n = std::min(count, kMaxBands);
    for (std::size_t i = 0; i < n; ++i) {
        StaticCarveBand b = bands != nullptr ? bands[i] : StaticCarveBand{};
        clampStatic(b);
        staticBands_[i] = b;
        if (!b.isActive) {
            staticBands_[i].isActive = false;
        }
        configureStaticBand(i);
    }
    staticCount_ = n;
}

void SidechainUnmasker::setStaticBands(const std::vector<StaticCarveBand> &bands) noexcept {
    setStaticBands(bands.data(), bands.size());
}

void SidechainUnmasker::updateStaticBands(const std::vector<StaticCarveBand> &bands) noexcept {
    updateStaticBands(bands.data(), bands.size());
}

void SidechainUnmasker::updateStaticBands(const StaticCarveBand *bands,
                                          std::size_t count) noexcept {
    const std::size_t n = std::min(count, kMaxBands);
    for (std::size_t i = 0; i < kMaxBands; ++i) {
        StaticCarveBand cfg = (i < n && bands != nullptr) ? bands[i] : StaticCarveBand{};
        clampStatic(cfg);
        if (i >= n) {
            if (!sameStaticConfig(staticBands_[i], cfg)) {
                staticBands_[i] = cfg;
                staticRuntime_[i].carveFilter.reset();
                staticRuntime_[i].lastAppliedDb = 0.0f;
            }
            continue;
        }
        if (sameStaticConfig(staticBands_[i], cfg)) {
            continue;
        }
        staticBands_[i] = cfg;
        staticRuntime_[i].carveFilter.reset();
        configureStaticBand(i);
    }
    staticCount_ = n;
}

std::size_t SidechainUnmasker::staticBandCount() const noexcept { return staticCount_; }

void SidechainUnmasker::setSidechainBands(const SidechainBandConfig *bands,
                                          std::size_t count) noexcept {
    sideCount_ = 0;
    for (std::size_t i = 0; i < kMaxBands; ++i) {
        sideBands_[i] = SidechainBandConfig{};
        sideRuntime_[i].sideFilter.reset();
        sideRuntime_[i].envelope = 0.0f;
        sideRuntime_[i].lastReductionDb = 0.0f;
        sideRuntime_[i].lastAppliedDb = 0.0f;
        sideRuntime_[i].updateCounter = 0;
    }
    const std::size_t n = std::min(count, kMaxBands);
    for (std::size_t i = 0; i < n; ++i) {
        SidechainBandConfig c = bands != nullptr ? bands[i] : SidechainBandConfig{};
        clampSidechain(c);
        sideBands_[i] = c;
        configureSidechainBand(i);
    }
    sideCount_ = n;
}

void SidechainUnmasker::setSidechainBands(const std::vector<SidechainBandConfig> &bands) noexcept {
    setSidechainBands(bands.data(), bands.size());
}

void SidechainUnmasker::updateSidechainBands(
    const std::vector<SidechainBandConfig> &bands) noexcept {
    updateSidechainBands(bands.data(), bands.size());
}

void SidechainUnmasker::updateSidechainBands(const SidechainBandConfig *bands,
                                             std::size_t count) noexcept {
    const std::size_t n = std::min(count, kMaxBands);
    for (std::size_t i = 0; i < kMaxBands; ++i) {
        SidechainBandConfig cfg = (i < n && bands != nullptr) ? bands[i] : SidechainBandConfig{};
        clampSidechain(cfg);
        if (i >= n) {
            if (!sameSidechainConfig(sideBands_[i], cfg)) {
                sideBands_[i] = cfg;
                sideRuntime_[i].sideFilter.reset();
                sideRuntime_[i].envelope = 0.0f;
                sideRuntime_[i].lastReductionDb = 0.0f;
                sideRuntime_[i].lastAppliedDb = 0.0f;
                sideRuntime_[i].updateCounter = 0;
            }
            continue;
        }
        if (sameSidechainConfig(sideBands_[i], cfg)) {
            continue; // keep detector / envelope state
        }
        if (sameSidechainConfigExceptMaxReduction(sideBands_[i], cfg)) {
            // Reduction controls changed: keep detector/envelope/filter state.
            sideBands_[i].maxReductionDb = cfg.maxReductionDb;
            sideBands_[i].reductionScale = cfg.reductionScale;
            continue;
        }
        sideBands_[i] = cfg;
        sideRuntime_[i].sideFilter.reset();
        configureSidechainBand(i);
    }
    sideCount_ = n;
}

std::size_t SidechainUnmasker::sidechainBandCount() const noexcept { return sideCount_; }

void SidechainUnmasker::configureStaticBand(std::size_t index) noexcept {
    if (index >= kMaxBands) {
        return;
    }
    StaticCarveBand &b = staticBands_[index];
    BandRuntime &rt = staticRuntime_[index];
    rt.carveFilter.configure(BiquadType::Peaking, sampleRate_, b.frequencyHz, b.q, b.gainDb);
    rt.lastAppliedDb = b.gainDb;
}

void SidechainUnmasker::configureSidechainBand(std::size_t index) noexcept {
    if (index >= kMaxBands) {
        return;
    }
    SidechainBandConfig &c = sideBands_[index];
    BandRuntime &rt = sideRuntime_[index];
    rt.sideFilter.configure(BiquadType::Peaking, sampleRate_, c.frequencyHz, c.q, 0.0f);
    const float attackMs = c.attackMs;
    const float releaseMs = c.releaseMs;
    rt.attackCoeff = 1.0f - std::exp(-1.0f / (attackMs * 0.001f * static_cast<float>(sampleRate_)));
    rt.releaseCoeff =
        1.0f - std::exp(-1.0f / (releaseMs * 0.001f * static_cast<float>(sampleRate_)));
    if (!std::isfinite(rt.attackCoeff)) {
        rt.attackCoeff = 0.0f;
    }
    if (!std::isfinite(rt.releaseCoeff)) {
        rt.releaseCoeff = 0.0f;
    }
    rt.attackCoeff = std::clamp(rt.attackCoeff, 0.0f, 1.0f);
    rt.releaseCoeff = std::clamp(rt.releaseCoeff, 0.0f, 1.0f);
    rt.envelope = 0.0f;
    rt.lastDetectorDb = std::numeric_limits<float>::quiet_NaN();
    rt.lastReductionDb = 0.0f;
    rt.lastAppliedDb = 0.0f;
    rt.updateCounter = 0;
}

float SidechainUnmasker::envelopeStep(float env, float level, float attackCoeff,
                                      float releaseCoeff) const noexcept {
    if (level > env) {
        env += attackCoeff * (level - env);
    } else {
        env += releaseCoeff * (level - env);
    }
    flushDenormal(env);
    return env;
}

float SidechainUnmasker::sidechainReductionDb(const SidechainBandConfig &cfg,
                                              float levelDb) const noexcept {
    if (levelDb <= cfg.thresholdDb) {
        return 0.0f;
    }
    float reductionDb = -(levelDb - cfg.thresholdDb) * (1.0f - 1.0f / cfg.ratio);
    reductionDb *= cfg.reductionScale;
    if (reductionDb < cfg.maxReductionDb) {
        reductionDb = cfg.maxReductionDb;
    }
    if (reductionDb > 0.0f) {
        reductionDb = 0.0f;
    }
    if (!std::isfinite(reductionDb)) {
        reductionDb = 0.0f;
    }
    return reductionDb;
}

void SidechainUnmasker::processStereoInPlace(const float *vocalKeyStereo, float *synthStereoInOut,
                                             std::size_t numFrames) noexcept {
    if (synthStereoInOut == nullptr || numFrames == 0) {
        return;
    }

    if (mode_ == UnmaskingMode::Off) {
        for (std::size_t i = 0; i < staticCount_; ++i) {
            sideRuntime_[i].lastReductionDb = 0.0f;
        }
        for (std::size_t i = 0; i < sideCount_; ++i) {
            sideRuntime_[i].lastReductionDb = 0.0f;
        }
        return;
    }

    if (mode_ == UnmaskingMode::StaticCarve) {
        for (std::size_t b = 0; b < staticCount_; ++b) {
            if (!staticBands_[b].isActive) {
                continue;
            }
            staticRuntime_[b].carveFilter.processStereoInPlace(synthStereoInOut, numFrames);
        }
        for (std::size_t i = 0; i < sideCount_; ++i) {
            sideRuntime_[i].lastReductionDb = 0.0f;
        }
        return;
    }

    // SidechainDynamic
    const float *vocal = vocalKeyStereo;
    for (std::size_t frame = 0; frame < numFrames; ++frame) {
        float vocalLevel = 0.0f;
        if (vocal != nullptr) {
            const float l = vocal[2 * frame];
            const float r = vocal[2 * frame + 1];
            vocalLevel = std::max(std::fabs(l), std::fabs(r));
            flushDenormal(vocalLevel);
        }

        for (std::size_t b = 0; b < sideCount_; ++b) {
            if (!sideBands_[b].isActive) {
                continue;
            }
            BandRuntime &rt = sideRuntime_[b];
            SidechainBandConfig &cfg = sideBands_[b];

            // envelope follower
            rt.envelope = envelopeStep(rt.envelope, vocalLevel, rt.attackCoeff, rt.releaseCoeff);

            float levelDb = -120.0f;
            if (rt.envelope > 1e-12f) {
                levelDb = 20.0f * std::log10(rt.envelope);
                if (!std::isfinite(levelDb)) {
                    levelDb = -120.0f;
                }
            }
            rt.lastDetectorDb = levelDb;
            float reductionDb = sidechainReductionDb(cfg, levelDb);

            rt.lastReductionDb = reductionDb;

            // update coefficients periodically
            bool update = false;
            if (rt.updateCounter == 0) {
                update = true;
            } else if (std::fabs(reductionDb - rt.lastAppliedDb) >= 0.05f) {
                update = true;
            }
            if (update) {
                rt.sideFilter.configure(BiquadType::Peaking, sampleRate_, cfg.frequencyHz, cfg.q,
                                        reductionDb);
                rt.lastAppliedDb = reductionDb;
            }
            rt.updateCounter++;
            if (rt.updateCounter >= 16) {
                rt.updateCounter = 0;
            }
        }

        // apply filters per band - but we process whole buffer at once below; instead
        // track. We'll apply after envelope? Need per-sample filtering.
    }

    // Apply sidechain filters to synth buffer in place, per band.
    for (std::size_t b = 0; b < sideCount_; ++b) {
        if (!sideBands_[b].isActive) {
            continue;
        }
        sideRuntime_[b].sideFilter.processStereoInPlace(synthStereoInOut, numFrames);
    }
}

void SidechainUnmasker::processMonoInPlace(const float *vocalKeyMono, float *synthMonoInOut,
                                           std::size_t numFrames) noexcept {
    if (synthMonoInOut == nullptr || numFrames == 0) {
        return;
    }

    if (mode_ == UnmaskingMode::Off) {
        for (std::size_t i = 0; i < sideCount_; ++i) {
            sideRuntime_[i].lastReductionDb = 0.0f;
        }
        return;
    }

    if (mode_ == UnmaskingMode::StaticCarve) {
        for (std::size_t b = 0; b < staticCount_; ++b) {
            if (!staticBands_[b].isActive) {
                continue;
            }
            staticRuntime_[b].carveFilter.processMonoInPlace(synthMonoInOut, numFrames);
        }
        for (std::size_t i = 0; i < sideCount_; ++i) {
            sideRuntime_[i].lastReductionDb = 0.0f;
        }
        return;
    }

    const float *vocal = vocalKeyMono;
    for (std::size_t frame = 0; frame < numFrames; ++frame) {
        float vocalLevel = 0.0f;
        if (vocal != nullptr) {
            vocalLevel = std::fabs(vocal[frame]);
            flushDenormal(vocalLevel);
        }

        for (std::size_t b = 0; b < sideCount_; ++b) {
            if (!sideBands_[b].isActive) {
                continue;
            }
            BandRuntime &rt = sideRuntime_[b];
            SidechainBandConfig &cfg = sideBands_[b];

            rt.envelope = envelopeStep(rt.envelope, vocalLevel, rt.attackCoeff, rt.releaseCoeff);

            float levelDb = -120.0f;
            if (rt.envelope > 1e-12f) {
                levelDb = 20.0f * std::log10(rt.envelope);
                if (!std::isfinite(levelDb)) {
                    levelDb = -120.0f;
                }
            }
            rt.lastDetectorDb = levelDb;
            float reductionDb = sidechainReductionDb(cfg, levelDb);
            rt.lastReductionDb = reductionDb;

            bool update = false;
            if (rt.updateCounter == 0) {
                update = true;
            } else if (std::fabs(reductionDb - rt.lastAppliedDb) >= 0.05f) {
                update = true;
            }
            if (update) {
                rt.sideFilter.configure(BiquadType::Peaking, sampleRate_, cfg.frequencyHz, cfg.q,
                                        reductionDb);
                rt.lastAppliedDb = reductionDb;
            }
            rt.updateCounter++;
            if (rt.updateCounter >= 16) {
                rt.updateCounter = 0;
            }
        }
    }

    for (std::size_t b = 0; b < sideCount_; ++b) {
        if (!sideBands_[b].isActive) {
            continue;
        }
        sideRuntime_[b].sideFilter.processMonoInPlace(synthMonoInOut, numFrames);
    }
}

float SidechainUnmasker::lastBandDetectorDb(std::size_t bandIndex) const noexcept {
    if (mode_ != UnmaskingMode::SidechainDynamic || bandIndex >= sideCount_ ||
        !sideBands_[bandIndex].isActive) {
        return std::numeric_limits<float>::quiet_NaN();
    }
    return sideRuntime_[bandIndex].lastDetectorDb;
}

float SidechainUnmasker::lastBandReductionDb(std::size_t bandIndex) const noexcept {
    if (mode_ == UnmaskingMode::SidechainDynamic) {
        if (bandIndex >= sideCount_) {
            return 0.0f;
        }
        return sideRuntime_[bandIndex].lastReductionDb;
    }
    if (mode_ == UnmaskingMode::StaticCarve) {
        if (bandIndex >= staticCount_) {
            return 0.0f;
        }
        return 0.0f;
    }
    return 0.0f;
}

float SidechainUnmasker::lastBandAppliedGainDb(std::size_t bandIndex) const noexcept {
    if (bandIndex >= kMaxBands) {
        return 0.0f;
    }
    if (mode_ == UnmaskingMode::StaticCarve && bandIndex < staticCount_ &&
        staticBands_[bandIndex].isActive) {
        return staticRuntime_[bandIndex].lastAppliedDb;
    }
    if (mode_ == UnmaskingMode::SidechainDynamic && bandIndex < sideCount_ &&
        sideBands_[bandIndex].isActive) {
        return sideRuntime_[bandIndex].lastAppliedDb;
    }
    return 0.0f;
}

std::vector<StaticCarveBand> buildStaticCarveFromFormants(const FftAnalyzer::ProblemZones &zones,
                                                          float defaultCutDb,
                                                          float defaultQ) noexcept {
    std::vector<StaticCarveBand> result;
    const std::size_t maxPeaks = std::min<std::size_t>(zones.formantPeaks.size(), 4);
    for (std::size_t i = 0; i < maxPeaks; ++i) {
        const auto &peak = zones.formantPeaks[i];
        float freq = peak.first;
        if (!std::isfinite(freq)) {
            continue;
        }
        if (freq < 500.0f || freq > 4000.0f) {
            continue;
        }
        StaticCarveBand band;
        band.frequencyHz = std::clamp(freq, 200.0f, 8000.0f);
        float cut = defaultCutDb;
        if (!std::isfinite(cut)) {
            cut = -3.0f;
        }
        cut = std::clamp(cut, -4.0f, -2.0f);
        band.gainDb = cut;
        float q = defaultQ;
        if (!std::isfinite(q)) {
            q = 3.0f;
        }
        q = std::clamp(q, 2.0f, 4.0f);
        band.q = q;
        band.isActive = true;
        result.push_back(band);
    }
    return result;
}

std::vector<SidechainBandConfig>
buildSidechainBandsFromFormants(const FftAnalyzer::ProblemZones &zones, float thresholdDb,
                                float ratio, float maxReductionDb) noexcept {
    std::vector<SidechainBandConfig> result;
    const std::size_t maxPeaks = std::min<std::size_t>(zones.formantPeaks.size(), 4);
    for (std::size_t i = 0; i < maxPeaks; ++i) {
        const auto &peak = zones.formantPeaks[i];
        float freq = peak.first;
        if (!std::isfinite(freq)) {
            continue;
        }
        if (freq < 500.0f || freq > 4000.0f) {
            continue;
        }
        SidechainBandConfig cfg;
        cfg.frequencyHz = std::clamp(freq, 200.0f, 8000.0f);
        cfg.q = 2.0f;
        cfg.thresholdDb = thresholdDb;
        cfg.ratio = ratio;
        cfg.attackMs = 5.0f;
        cfg.releaseMs = 50.0f;
        cfg.maxReductionDb = maxReductionDb;
        cfg.isActive = true;
        result.push_back(cfg);
    }
    return result;
}

} // namespace dsp
