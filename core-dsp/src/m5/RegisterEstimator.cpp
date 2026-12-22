#include "dsp/m5/RegisterEstimator.h"

#include <cmath>
#include <cstddef>
#include <limits>

namespace dsp::m5 {

namespace {
double clampd(double x, double lo, double hi) {
    if (x < lo)
        return lo;
    if (x > hi)
        return hi;
    return x;
}
double sigmoid(double x) {
    if (x >= 0) {
        double z = std::exp(-x);
        return 1.0 / (1.0 + z);
    }
    double z = std::exp(x);
    return z / (1.0 + z);
}
double smoothstep(double a, double b, double x) {
    double t = clampd((x - a) / (b - a), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
bool finite(double x) { return std::isfinite(x); }
bool validFlagsAll(std::uint32_t flags) {
    return (flags & ModulationFrame::ValidPitch) && (flags & ModulationFrame::ValidSpectral) &&
           (flags & ModulationFrame::ValidHnr);
}
} // namespace

RegisterEstimator::RegisterEstimator() = default;
RegisterEstimator::RegisterEstimator(double sampleRate) : RegisterEstimator(Config{sampleRate}) {}
RegisterEstimator::RegisterEstimator(const Config &cfg) : cfg_(cfg) {}
RegisterEstimator::RegisterEstimator(const VoiceProfile &chest, const VoiceProfile &falsetto)
    : RegisterEstimator(chest, falsetto, Config{}) {}
RegisterEstimator::RegisterEstimator(const VoiceProfile &chest, const VoiceProfile &falsetto,
                                     const Config &cfg)
    : cfg_(cfg), chest_(chest), falsetto_(falsetto), hasChest_(VoiceProfile::validate(chest)),
      hasFalsetto_(VoiceProfile::validate(falsetto)) {}

void RegisterEstimator::reset() noexcept {
    currentLabel_ = Label::Unknown;
    pendingLabel_ = Label::Unknown;
    hasPending_ = false;
    pendingStartSample_ = 0;
    lastRevision_ = 0;
    hasRevision_ = false;
}

void RegisterEstimator::setSampleRate(double sr) noexcept { cfg_.sampleRate = sr; }

void RegisterEstimator::setProfiles(const VoiceProfile &chest,
                                    const VoiceProfile &falsetto) noexcept {
    if (!VoiceProfile::validate(chest) || !VoiceProfile::validate(falsetto))
        return;
    chest_ = chest;
    falsetto_ = falsetto;
    hasChest_ = true;
    hasFalsetto_ = true;
    currentLabel_ = Label::Unknown;
    pendingLabel_ = Label::Unknown;
    hasPending_ = false;
    pendingStartSample_ = 0;
}
void RegisterEstimator::setChestProfile(const VoiceProfile &p) noexcept {
    if (!VoiceProfile::validate(p))
        return;
    chest_ = p;
    hasChest_ = true;
    currentLabel_ = Label::Unknown;
    hasPending_ = false;
}
void RegisterEstimator::setFalsettoProfile(const VoiceProfile &p) noexcept {
    if (!VoiceProfile::validate(p))
        return;
    falsetto_ = p;
    hasFalsetto_ = true;
    currentLabel_ = Label::Unknown;
    hasPending_ = false;
}
bool RegisterEstimator::setProfile(VoiceProfileIdentity identity, const VoiceProfile &p) noexcept {
    if (!VoiceProfile::validate(p))
        return false;
    if (identity == VoiceProfileIdentity::Chest) {
        chest_ = p;
        hasChest_ = true;
    } else {
        falsetto_ = p;
        hasFalsetto_ = true;
    }
    return true;
}

RegisterEstimator::Result RegisterEstimator::estimate(const ModulationFrame &frame, Mode mode,
                                                      std::int64_t sampleIndex) noexcept {
    // revision handling
    if (hasRevision_ && lastRevision_ != frame.revision) {
        reset();
        // neutral
        Result r;
        r.balance = 0.5;
        r.activity = 0.0;
        r.confidence = 0.0;
        r.neutral = true;
        r.valid = false;
        r.label = Result::Label::Unknown;
        lastRevision_ = frame.revision;
        hasRevision_ = true;
        return r;
    }
    if (!hasRevision_) {
        lastRevision_ = frame.revision;
        hasRevision_ = true;
    }
    std::uint32_t flags = frame.validFlags;
    std::int64_t si = sampleIndex;
    if (si < 0)
        si = frame.frameIndex;
    Result r = estimate(frame.freqHz, frame.spectralCentroidHz, frame.spectralFlatness, frame.hnrDb,
                        frame.pitchConfidence, frame.voiced, flags, mode, si);
    return r;
}

RegisterEstimator::Result RegisterEstimator::estimate(double f0, double centroid, double flatness,
                                                      double hnr, double pitchConfidence,
                                                      bool voiced, std::uint32_t validFlags,
                                                      Mode mode,
                                                      std::int64_t sampleIndex) noexcept {
    std::array<double, 4> x{};
    // feature validity
    bool featuresValid = true;
    if (!validFlagsAll(validFlags))
        featuresValid = false;
    if (!voiced)
        featuresValid = false;
    if (!finite(f0) || !finite(centroid) || !finite(flatness) || !finite(hnr) ||
        !finite(pitchConfidence))
        featuresValid = false;
    if (f0 <= 0.0 || centroid <= 0.0)
        featuresValid = false;
    if (flatness < 0.0 || flatness > 1.0)
        featuresValid = false;
    if (pitchConfidence < 0.5)
        featuresValid = false;

    // Do not classify the zero-initialized transform as a real observation.
    // Preserve the neutral path's hysteresis reset without discarding revision
    // tracking owned by the frame overload. Manual policy is unchanged.
    if (mode == Mode::Auto && !featuresValid) {
        Result neutral;
        updateHysteresis(neutral, sampleIndex);
        return neutral;
    }

    if (featuresValid) {
        x[0] = std::log2(f0 / 220.0);
        x[1] = std::log2(centroid / 1000.0);
        x[2] = std::log10(std::max(flatness, 1e-8));
        x[3] = hnr / 10.0;
    }

    return estimate(x, pitchConfidence, voiced, validFlags, mode, sampleIndex);
}

RegisterEstimator::Result RegisterEstimator::estimate(const std::array<double, 4> &x,
                                                      double pitchConfidence, bool voiced,
                                                      std::uint32_t validFlags, Mode mode,
                                                      std::int64_t sampleIndex) noexcept {
    Result r;
    r.balance = 0.5;
    r.activity = 0.0;
    r.confidence = 0.0;
    r.neutral = true;
    r.valid = false;
    r.label = Result::Label::Unknown;

    // Unspecified Manual (and unknown enum values) must never enter the Auto
    // classifier, even when calibrated profiles and valid features are present.
    if (mode != Mode::Auto && mode != Mode::ManualChest && mode != Mode::ManualFalsetto) {
        reset();
        return r;
    }

    // Determine feature validity again (basic).
    bool featuresValid = validFlagsAll(validFlags) && voiced && finite(pitchConfidence);
    // if x contains nonfinite?
    for (int i = 0; i < 4; ++i)
        if (!finite(x[i]))
            featuresValid = false;

    // manual modes
    if (mode == Mode::ManualChest || mode == Mode::ManualFalsetto) {
        // require valid voiced pitch and conf >=0.5
        bool ok = validFlagsAll(validFlags) && voiced && pitchConfidence >= 0.5 &&
                  finite(pitchConfidence);
        // pitch confidence threshold for valid pitch? flags imply >=0.7 maybe but accept.
        if (!ok) {
            // neutral return
            updateHysteresis(r, sampleIndex);
            return r;
        }
        if (mode == Mode::ManualChest)
            r.balance = 0.0;
        else
            r.balance = 1.0;
        r.confidence = clampd(pitchConfidence, 0.0, 1.0);
        r.activity = smoothstep(0.5, 0.8, r.confidence);
        r.neutral = (r.activity == 0.0);
        r.valid = true;
        if (r.neutral)
            r.balance = 0.5;
        updateHysteresis(r, sampleIndex);
        return r;
    }

    // Auto mode
    // Neutral conditions:
    if (!featuresValid) {
        updateHysteresis(r, sampleIndex);
        return r;
    }
    if (pitchConfidence < 0.5) {
        updateHysteresis(r, sampleIndex);
        return r;
    }
    if (!hasChest_ || !hasFalsetto_) {
        updateHysteresis(r, sampleIndex);
        return r;
    }
    if (!chest_.calibrated || !falsetto_.calibrated || !chest_.present || !falsetto_.present) {
        updateHysteresis(r, sampleIndex);
        return r;
    }

    // z and distances
    double Dc = 0.0, Df = 0.0;
    const double w[4] = {0.15, 0.35, 0.25, 0.25};
    for (int i = 0; i < 4; ++i) {
        double zc = (x[i] - chest_.mu[i]) / chest_.sigma[i];
        zc = clampd(zc, -8.0, 8.0);
        double zf = (x[i] - falsetto_.mu[i]) / falsetto_.sigma[i];
        zf = clampd(zf, -8.0, 8.0);
        Dc += w[i] * zc * zc;
        Df += w[i] * zf * zf;
    }
    double bRaw = sigmoid((Dc - Df) / 2.0);
    double fit = std::exp(-0.5 * std::min(Dc, Df));
    double separation = std::fabs(2.0 * bRaw - 1.0);
    double conf = clampd(pitchConfidence * fit * separation, 0.0, 1.0);

    if (conf < 0.5) {
        updateHysteresis(r, sampleIndex);
        return r; // neutral defaults
    }

    r.balance = bRaw; // continuous balance is bRaw? PDF bRaw falsetto balance. Yes.
    r.confidence = conf;
    r.activity = smoothstep(0.5, 0.8, conf);
    r.valid = true;
    r.neutral = false;
    updateHysteresis(r, sampleIndex);
    return r;
}

RegisterEstimator::Result RegisterEstimator::estimate(const VoiceProfile &chest,
                                                      const VoiceProfile &falsetto,
                                                      const ModulationFrame &frame, Mode mode,
                                                      double sampleRate,
                                                      std::int64_t sampleIndex) noexcept {
    RegisterEstimator est(chest, falsetto, Config{sampleRate});
    return est.estimate(frame, mode, sampleIndex);
}

RegisterEstimator::Result
RegisterEstimator::estimate(const VoiceProfile &chest, const VoiceProfile &falsetto, double f0,
                            double centroid, double flatness, double hnr, double pitchConfidence,
                            bool voiced, std::uint32_t validFlags, Mode mode, double sampleRate,
                            std::int64_t sampleIndex) noexcept {
    RegisterEstimator est(chest, falsetto, Config{sampleRate});
    return est.estimate(f0, centroid, flatness, hnr, pitchConfidence, voiced, validFlags, mode,
                        sampleIndex);
}

std::optional<std::int64_t> RegisterEstimator::pendingChangeSample() const noexcept {
    if (!hasPending_)
        return std::nullopt;
    const double dwell = std::ceil(0.15 * cfg_.sampleRate);
    if (!(dwell >= 0.0 && dwell < 0x1p63))
        return std::nullopt;
    const auto samples = static_cast<std::int64_t>(dwell);
    if (pendingStartSample_ > std::numeric_limits<std::int64_t>::max() - samples)
        return std::nullopt;
    return pendingStartSample_ + samples;
}

void RegisterEstimator::updateHysteresis(Result &r, std::int64_t sampleIndex) noexcept {
    // If inactive/neutral, report Unknown and clear pending.
    bool active = r.valid && r.activity > 0.0;
    if (!active) {
        currentLabel_ = Label::Unknown;
        hasPending_ = false;
        r.label = Result::Label::Unknown;
        return;
    }
    // revision handling not here (sampleIndex based).
    // candidate
    Label candidate = Label::Unknown;
    if (r.balance >= 0.65)
        candidate = Label::Falsetto;
    else if (r.balance <= 0.35)
        candidate = Label::Chest;
    // clear pending on low-quality? already active ensures conf>=0.5.

    // If in deadband, retain previous label and clear pending? We'll clear pending.
    if (candidate == Label::Unknown || candidate == currentLabel_) {
        hasPending_ = false;
    } else {
        if (!hasPending_ || pendingLabel_ != candidate) {
            hasPending_ = true;
            pendingLabel_ = candidate;
            pendingStartSample_ = sampleIndex >= 0 ? sampleIndex : 0;
        }
        const auto now = sampleIndex >= 0 ? sampleIndex : 0;
        if (const auto change = pendingChangeSample(); change && now >= *change) {
            currentLabel_ = pendingLabel_;
            hasPending_ = false;
        }
    }
    // map
    if (currentLabel_ == Label::Unknown)
        r.label = Result::Label::Unknown;
    else if (currentLabel_ == Label::Chest)
        r.label = Result::Label::Chest;
    else
        r.label = Result::Label::Falsetto;
}

} // namespace dsp::m5
