#include "dsp/m5/VoiceProfile.h"

#include "dsp/VoiceAnalyzer.h"
#include "dsp/m5/M5FeatureExtractor.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numeric>
#include <vector>

namespace dsp::m5 {

namespace {
double medianSorted(std::vector<double> v) {
    if (v.empty())
        return 0.0;
    std::sort(v.begin(), v.end());
    const std::size_t n = v.size();
    if (n % 2 == 1)
        return v[n / 2];
    return 0.5 * (v[n / 2 - 1] + v[n / 2]);
}
bool finite(double x) { return std::isfinite(x); }
} // namespace

bool VoiceProfile::valid() const noexcept {
    std::string err;
    return validate(*this, &err);
}

bool VoiceProfile::validate(const VoiceProfile &p, std::string *error) noexcept {
    auto fail = [&](const char *msg) {
        if (error)
            *error = msg;
        return false;
    };
    if (p.identity != VoiceProfileIdentity::Chest && p.identity != VoiceProfileIdentity::Falsetto)
        return fail("bad identity");
    if (!finite(p.sampleRate) || p.sampleRate <= 0)
        return fail("bad samplerate");
    if (p.formantCount > 3)
        return fail("formant count");
    double prev = 0.0;
    for (std::size_t i = 0; i < p.formantCount; ++i) {
        if (!finite(p.formants[i]))
            return fail("nonfinite formant");
        if (p.formants[i] < 200.0 || p.formants[i] > 4000.0)
            return fail("formant range");
        if (i > 0 && !(p.formants[i] > prev))
            return fail("formants not increasing");
        prev = p.formants[i];
    }
    // calibration stats
    if (p.calibrated) {
        for (int i = 0; i < 4; ++i) {
            if (!finite(p.mu[i]) || !finite(p.sigma[i]))
                return fail("nonfinite stats");
            const double floorv = (i < 3) ? 0.25 : 0.30;
            if (p.sigma[i] < floorv - 1e-12)
                return fail("sigma floor");
        }
        if (p.eligibleFrameCount < 100)
            return fail("insufficient eligible");
    }
    // band counts
    if (p.dynamicBandCount > kMaxBands || p.staticCarveBandCount > kMaxBands ||
        p.sidechainBandCount > kMaxBands)
        return fail("band count");
    return true;
}

void VoiceProfile::setDisplayName(const char *name) noexcept {
    std::memset(displayName.data(), 0, displayName.size());
    if (!name)
        return;
    std::size_t i = 0;
    while (i + 1 < displayName.size() && name[i] != '\0') {
        displayName[i] = name[i];
        ++i;
    }
}

namespace {
bool eligibleFrame(const ModulationFrame &f) {
    if (!(f.validFlags & ModulationFrame::ValidPitch))
        return false;
    if (!(f.validFlags & ModulationFrame::ValidSpectral))
        return false;
    if (!(f.validFlags & ModulationFrame::ValidHnr))
        return false;
    if (!f.voiced)
        return false;
    if (!std::isfinite(f.pitchConfidence) || f.pitchConfidence < 0.7f)
        return false;
    if (!std::isfinite(f.freqHz) || !std::isfinite(f.spectralCentroidHz) ||
        !std::isfinite(f.spectralFlatness) || !std::isfinite(f.hnrDb))
        return false;
    if (f.freqHz <= 0.0 || f.spectralCentroidHz <= 0.0)
        return false;
    if (f.spectralFlatness < 0.0 || f.spectralFlatness > 1.0)
        return false;
    return true;
}
} // namespace

static VoiceProfileCalibrationResult calibrateFromFrames(const std::vector<ModulationFrame> &frames,
                                                         double sampleRate,
                                                         VoiceProfileIdentity identity,
                                                         const VoiceAnalysis *analysis) {
    VoiceProfileCalibrationResult res;
    res.diagnostics.totalFrames = frames.size();
    // T1 calibration operates at 48 kHz. Admit before integer conversion or
    // duration arithmetic, including for the public raw-frame entry point.
    if (sampleRate != 48000.0) {
        res.error = "unsupported sample rate";
        return res;
    }
    const auto revision = frames.empty() ? 0 : frames.front().revision;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        if (frames[i].frameIndex < 0 ||
            (i != 0 && frames[i].frameIndex <= frames[i - 1].frameIndex)) {
            res.error = "invalid frame order";
            return res;
        }
        if (frames[i].revision != revision) {
            res.error = "frame revision mismatch";
            return res;
        }
    }

    std::vector<std::array<double, 4>> xs;
    xs.reserve(frames.size());
    std::int64_t firstSample = 0, lastSample = 0;
    bool haveEligible = false;
    std::size_t rejected = 0;
    for (const auto &f : frames) {
        if (!eligibleFrame(f)) {
            ++rejected;
            continue;
        }
        std::array<double, 4> x{};
        x[0] = std::log2(f.freqHz / 220.0);
        x[1] = std::log2(f.spectralCentroidHz / 1000.0);
        x[2] = std::log10(std::max(f.spectralFlatness, 1e-8f));
        x[3] = f.hnrDb / 10.0;
        xs.push_back(x);
        if (!haveEligible) {
            firstSample = f.frameIndex;
            haveEligible = true;
        }
        lastSample = f.frameIndex;
    }
    res.diagnostics.eligibleFrames = xs.size();
    res.diagnostics.rejectedFrames = rejected;
    res.diagnostics.eligibleSpanSamples = haveEligible ? lastSample - firstSample : 0;

    if (xs.size() < 100) {
        res.error = "insufficient eligible frames";
        return res;
    }
    // spanning at least one second
    if (res.diagnostics.eligibleSpanSamples < static_cast<std::int64_t>(sampleRate)) {
        res.error = "insufficient time span";
        return res;
    }

    // compute medians and robust scales
    VoiceProfile prof;
    prof.identity = identity;
    prof.present = true;
    prof.calibrated = true;
    prof.sampleRate = sampleRate;
    prof.sourceRevision = revision;
    prof.totalFrameCount = frames.size();
    prof.eligibleFrameCount = xs.size();
    prof.rejectedFrameCount = rejected;

    const double floors[4] = {0.25, 0.25, 0.25, 0.30};
    for (int i = 0; i < 4; ++i) {
        std::vector<double> col;
        col.reserve(xs.size());
        for (const auto &x : xs)
            col.push_back(x[i]);
        double mu = medianSorted(col);
        std::vector<double> dev;
        dev.reserve(col.size());
        for (double v : col)
            dev.push_back(std::fabs(v - mu));
        double mad = medianSorted(dev);
        double sigma = std::max(1.4826 * mad, floors[i]);
        prof.mu[i] = mu;
        prof.sigma[i] = sigma;
        prof.center[i] = mu;
        prof.scale[i] = sigma;
        prof.featureMedians[i] = mu;
        prof.robustScales[i] = sigma;
        prof.medians[i] = mu;
        prof.scales[i] = sigma;

        res.diagnostics.medians[i] = mu;
        res.diagnostics.robustScales[i] = sigma;
    }

    // display name
    if (identity == VoiceProfileIdentity::Chest)
        prof.setDisplayName("Chest");
    else
        prof.setDisplayName("Falsetto");

    // attach analysis if provided
    if (analysis) {
        prof.formantCount = std::min<std::size_t>(analysis->formants.size(), 3);
        for (std::size_t i = 0; i < prof.formantCount; ++i)
            prof.formants[i] = analysis->formants[i].first;
        prof.boom = analysis->boom;
        prof.resonance = analysis->resonance;
        prof.sibilance = analysis->sibilance;
        prof.dynamicBandCount = std::min(analysis->dynamicBands.size(), prof.kMaxBands);
        for (std::size_t i = 0; i < prof.dynamicBandCount; ++i)
            prof.dynamicBands[i] = analysis->dynamicBands[i];
        prof.staticCarveBandCount = std::min(analysis->staticCarveBands.size(), prof.kMaxBands);
        for (std::size_t i = 0; i < prof.staticCarveBandCount; ++i)
            prof.staticCarveBands[i] = analysis->staticCarveBands[i];
        prof.sidechainBandCount = std::min(analysis->sidechainBands.size(), prof.kMaxBands);
        for (std::size_t i = 0; i < prof.sidechainBandCount; ++i)
            prof.sidechainBands[i] = analysis->sidechainBands[i];
    }

    if (!VoiceProfile::validate(prof)) {
        res.error = "invalid profile";
        return res;
    }
    res.ok = true;
    res.profile = prof;
    return res;
}

VoiceProfileCalibrationResult VoiceProfileCalibrator::calibrate(const ModulationTimeline &timeline,
                                                                VoiceProfileIdentity identity,
                                                                const VoiceAnalysis *analysis) {
    if (!timeline.valid()) {
        VoiceProfileCalibrationResult res;
        res.error = "invalid timeline";
        return res;
    }
    std::vector<ModulationFrame> frames(timeline.frames().begin(), timeline.frames().end());
    return calibrateFromFrames(frames, timeline.sampleRate(), identity, analysis);
}

VoiceProfileCalibrationResult
VoiceProfileCalibrator::calibrate(const std::vector<ModulationFrame> &frames, double sampleRate,
                                  VoiceProfileIdentity identity, const VoiceAnalysis *analysis) {
    return calibrateFromFrames(frames, sampleRate, identity, analysis);
}

VoiceProfileCalibrationResult
VoiceProfileCalibrator::calibrate(const float *pcm, std::size_t count, double sampleRate,
                                  VoiceProfileIdentity identity, const VoiceAnalysis *analysis,
                                  const ModulationTimeline *timeline) {
    if (sampleRate != 48000.0) {
        VoiceProfileCalibrationResult res;
        res.error = "unsupported sample rate";
        return res;
    }
    if (timeline) {
        return calibrate(*timeline, identity, analysis);
    }
    if (pcm == nullptr && count != 0) {
        VoiceProfileCalibrationResult res;
        res.error = "missing PCM";
        return res;
    }
    // Run feature extractor.
    M5FeatureExtractor::Config cfg;
    cfg.sampleRate = static_cast<std::int32_t>(sampleRate);
    cfg.windowSize = 2048;
    cfg.hopSize = 512;
    M5FeatureExtractor ext(cfg);
    ModulationTimeline tl = ext.extract(1, pcm, count);
    if (!tl.valid()) {
        VoiceProfileCalibrationResult res;
        res.error = tl.error();
        return res;
    }
    return calibrate(tl, identity, analysis);
}

VoiceProfileCalibrationResult calibrateVoiceProfile(const ModulationTimeline &timeline,
                                                    VoiceProfileIdentity identity,
                                                    const VoiceAnalysis *analysis) {
    return VoiceProfileCalibrator::calibrate(timeline, identity, analysis);
}
VoiceProfileCalibrationResult calibrateVoiceProfile(const std::vector<ModulationFrame> &frames,
                                                    double sampleRate,
                                                    VoiceProfileIdentity identity,
                                                    const VoiceAnalysis *analysis) {
    return VoiceProfileCalibrator::calibrate(frames, sampleRate, identity, analysis);
}
VoiceProfileCalibrationResult calibrateVoiceProfile(const float *pcm, std::size_t count,
                                                    double sampleRate,
                                                    VoiceProfileIdentity identity,
                                                    const VoiceAnalysis *analysis,
                                                    const ModulationTimeline *timeline) {
    return VoiceProfileCalibrator::calibrate(pcm, count, sampleRate, identity, analysis, timeline);
}

VoiceProfileCalibrationResult VoiceProfile::calibrate(const ModulationTimeline &timeline,
                                                      VoiceProfileIdentity identity,
                                                      const VoiceAnalysis *analysis) {
    return VoiceProfileCalibrator::calibrate(timeline, identity, analysis);
}
VoiceProfileCalibrationResult VoiceProfile::calibrate(const std::vector<ModulationFrame> &frames,
                                                      double sampleRate,
                                                      VoiceProfileIdentity identity,
                                                      const VoiceAnalysis *analysis) {
    return VoiceProfileCalibrator::calibrate(frames, sampleRate, identity, analysis);
}
VoiceProfileCalibrationResult VoiceProfile::calibrate(const float *pcm, std::size_t count,
                                                      double sampleRate,
                                                      VoiceProfileIdentity identity,
                                                      const VoiceAnalysis *analysis,
                                                      const ModulationTimeline *timeline) {
    return VoiceProfileCalibrator::calibrate(pcm, count, sampleRate, identity, analysis, timeline);
}

} // namespace dsp::m5
