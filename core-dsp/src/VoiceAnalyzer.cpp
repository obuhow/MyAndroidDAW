#include "dsp/VoiceAnalyzer.h"

#include "dsp/FftAnalyzer.h"

#include <algorithm>
#include <cmath>

namespace dsp {

namespace {

// M4 starting profiles of the E2E workflow: 200 Hz (Q 1.5), 600 Hz (Q 2.5) and a
// 7.5 kHz de-esser. The zones decide which of them are proposed.
DynamicBandConfig makeDynamicBand(float frequencyHz, float q, float thresholdDb, float ratio,
                                  float attackMs, float releaseMs, float depthDb) noexcept {
    DynamicBandConfig band;
    band.frequencyHz = frequencyHz;
    band.q = q;
    band.thresholdDb = thresholdDb;
    band.ratio = ratio;
    band.attackMs = attackMs;
    band.releaseMs = releaseMs;
    band.depthDb = depthDb;
    band.isActive = true;
    return band;
}

} // namespace

VoiceAnalyzer::VoiceAnalyzer(double sampleRate) noexcept { setSampleRate(sampleRate); }

void VoiceAnalyzer::setSampleRate(double sampleRate) noexcept {
    if (!std::isfinite(sampleRate) || sampleRate <= 0.0) {
        sampleRate = 48000.0;
    }
    sampleRate_ = sampleRate;
}

VoiceAnalysis VoiceAnalyzer::analyze(const float *mono, std::size_t numFrames) noexcept {
    VoiceAnalysis result;
    if (mono == nullptr || numFrames == 0) {
        return result;
    }

    FftAnalyzer::Config cfg;
    cfg.sampleRate = static_cast<std::int32_t>(sampleRate_);
    // The FFT size must be a power of two: a short clip falls back to 2048.
    cfg.fftSize = numFrames >= 4096 ? 4096 : 2048;
    cfg.hopSize = cfg.fftSize / 4;
    FftAnalyzer analyzer(cfg);

    const std::vector<float> ltas = analyzer.computeLtas(mono, numFrames);
    if (ltas.empty()) {
        return result;
    }

    const FftAnalyzer::ProblemZones zones = analyzer.detectProblemZones(ltas);
    result.formants = zones.formantPeaks;
    result.boom = zones.boom_150_300;
    result.resonance = zones.resonance_500_1000;
    result.sibilance = zones.sibilance_6k_9k;

    // Vocal cuts from the measured problem zones.
    if (result.boom) {
        result.dynamicBands.push_back(
            makeDynamicBand(200.0f, 1.5f, -20.0f, 3.0f, 5.0f, 80.0f, -6.0f));
    }
    if (result.resonance) {
        result.dynamicBands.push_back(
            makeDynamicBand(600.0f, 2.5f, -20.0f, 3.0f, 5.0f, 80.0f, -5.0f));
    }
    if (result.sibilance) {
        result.dynamicBands.push_back(
            makeDynamicBand(7500.0f, 2.5f, -18.0f, 4.0f, 2.0f, 60.0f, -6.0f));
    }

    // Keys unmasking bands from the measured formants.
    result.staticCarveBands = buildStaticCarveFromFormants(zones);
    result.sidechainBands = buildSidechainBandsFromFormants(zones);

    return result;
}

} // namespace dsp
