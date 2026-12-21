#include "dsp/m5/GhostHarmonySelector.h"

#include "HarmonicReturnsFilters.h"

#include <limits>

namespace dsp::m5 {
namespace {

constexpr std::array<int, 4> kIntervals{3, 4, 8, 9};
constexpr std::array<double, 4> kJustRatios{6.0 / 5, 5.0 / 4, 8.0 / 5, 5.0 / 3};
constexpr std::array<int, 12> kBassScores{5, -100, 0, 20, 20, 5, -100, 10, 20, 20, 0, -100};
constexpr unsigned kMajorMask =
    (1u << 0) | (1u << 2) | (1u << 4) | (1u << 5) | (1u << 7) | (1u << 9) | (1u << 11);
constexpr unsigned kMinorMask =
    (1u << 0) | (1u << 2) | (1u << 3) | (1u << 5) | (1u << 7) | (1u << 8) | (1u << 10);
constexpr int kMaxHop = 512;

int pitchClass(int semitones) noexcept { return (semitones + 132) % 12; }

bool midiValid(int midi) noexcept { return midi >= 0 && midi <= 127; }

} // namespace

GhostCandidate GhostHarmonySelector::choose(int vocal, int bass, int root, Scale scale, bool sixths,
                                            GhostCandidate previous, int intervalMask) noexcept {
    if (!midiValid(vocal) || !midiValid(bass)) {
        return {};
    }
    const unsigned keys = scale == Scale::Major   ? kMajorMask
                          : scale == Scale::Minor ? kMinorMask
                                                  : 0;
    if (keys != 0 && (root < 0 || root >= 12)) {
        return {};
    }
    GhostCandidate best{};
    GhostCandidate retained{};
    for (std::size_t i = 0; i < (sixths ? kIntervals.size() : 2); ++i) {
        const int interval = kIntervals[i];
        if (!(intervalMask & (1 << interval))) {
            continue;
        }
        const int original = vocal + interval;
        const int folded = original > 84   ? original - 12 * ((original - 84 + 11) / 12)
                           : original < 48 ? original + 12 * ((48 - original + 11) / 12)
                                           : original;
        const int bassRelative = pitchClass(folded - bass);
        int score = kBassScores[bassRelative];
        if (score < 0 || pitchClass(folded - vocal) == 0) {
            continue;
        }
        score += interval < 8 ? 12 : 10;
        if (bassRelative == 0 || bassRelative == 7) {
            score -= 10;
        }
        if (keys != 0) {
            const bool diatonic = (keys & (1u << pitchClass(folded - root))) != 0;
            score += diatonic ? 20 : -30;
            if (!diatonic) {
                continue;
            }
        }
        if (score < 20) {
            continue;
        }
        const GhostCandidate candidate{folded, interval, score};
        if (score > best.scoreTenths) {
            best = candidate;
        }
        if (folded == previous.midi && interval == previous.interval) {
            retained = candidate;
        }
    }
    return retained.midi >= 0 && best.scoreTenths - retained.scoreTenths <= 5 ? retained : best;
}

bool GhostHarmonySelector::prepare(const Config &config) noexcept {
    if (!detail::supportedRate(config.sampleRate) || config.minSustainMs < 150 ||
        (config.intervalMask & ~kAllIntervals) != 0) {
        return false;
    }
    config_ = config;
    sustain_ = (static_cast<std::int64_t>(config.sampleRate) * config.minSustainMs + 999) / 1000;
    for (std::size_t i = 0; i < jiCents_.size(); ++i) {
        jiCents_[i] = 1200 * std::log2(kJustRatios[i]) - 100 * kIntervals[i];
    }
    reset();
    return true;
}

void GhostHarmonySelector::withdraw() noexcept {
    firstStable_ = -1;
    selected_ = {};
    previousVocal_ = -1;
    previousBass_ = -1;
    dirty_ = true;
}

void GhostHarmonySelector::reset() noexcept {
    withdraw();
    vocalTimestamp_ = -1;
    vocalUntil_ = -1;
    contextTimestamp_ = -1;
    contextUntil_ = -1;
    lastTick_ = -1;
    vocalMidi_ = -1;
    bassMidi_ = -1;
    envelope_ = 0;
    residual_ = 0;
    keyRoot_ = 0;
    scale_ = Scale::Unknown;
}

void GhostHarmonySelector::setRevisions(std::uint64_t vocal, std::uint64_t harmonic) noexcept {
    if (vocal != revision_ || harmonic != harmonicRevision_) {
        revision_ = vocal;
        harmonicRevision_ = harmonic;
        reset();
    }
}

void GhostHarmonySelector::updateVocal(const ModulationFrame &frame, std::int64_t sample, int hop,
                                       const TuningCenter &center) noexcept {
    if (revision_ == 0 || frame.revision != revision_ || sample < 0 || frame.frameIndex != sample ||
        sample <= vocalTimestamp_ || hop <= 0 || hop > kMaxHop ||
        sample > std::numeric_limits<std::int64_t>::max() - hop ||
        !(frame.validFlags & ModulationFrame::ValidPitch) || !frame.voiced ||
        !midiValid(frame.midiNote) || !std::isfinite(frame.freqHz) || frame.freqHz <= 0 ||
        !std::isfinite(frame.centsDeviation) || !std::isfinite(frame.pitchConfidence) ||
        frame.pitchConfidence < .8f || frame.pitchConfidence > 1) {
        vocalUntil_ = -1;
        withdraw();
        return;
    }
    if (sample != vocalUntil_ || vocalMidi_ != frame.midiNote) {
        withdraw();
    }
    vocalTimestamp_ = sample;
    vocalUntil_ = sample + hop;
    vocalMidi_ = frame.midiNote;
    envelope_ =
        (frame.validFlags & ModulationFrame::ValidEnvelope) && std::isfinite(frame.vocalEnvelope)
            ? std::clamp(frame.vocalEnvelope, 0.0f, 1.0f)
            : 0.0f;
    residual_ = center.reliable && center.revision == revision_ && center.midi == vocalMidi_ &&
                        std::isfinite(center.residualCents)
                    ? center.residualCents
                    : 0.0;
}

void GhostHarmonySelector::updateContext(const HarmonicContextFrame &frame, std::int64_t sample,
                                         std::int64_t validUntil) noexcept {
    if (harmonicRevision_ == 0 || frame.revision != harmonicRevision_ || frame.frameIndex < 0 ||
        frame.frameIndex > sample || sample >= validUntil ||
        validUntil - frame.frameIndex > kMaxHop ||
        !(frame.validFlags & HarmonicContextFrame::ValidBass) || !midiValid(frame.bassMidiNote)) {
        contextUntil_ = -1;
        withdraw();
        return;
    }
    if (contextUntil_ < sample) {
        withdraw();
    }
    const bool known = (frame.validFlags & HarmonicContextFrame::ValidKey) && frame.keyRoot < 12 &&
                       (frame.scale == Scale::Major || frame.scale == Scale::Minor);
    const auto scale = known ? frame.scale : Scale::Unknown;
    dirty_ =
        dirty_ || bassMidi_ != frame.bassMidiNote || scale_ != scale || keyRoot_ != frame.keyRoot;
    bassMidi_ = frame.bassMidiNote;
    scale_ = scale;
    keyRoot_ = frame.keyRoot;
    contextTimestamp_ = sample;
    contextUntil_ = validUntil;
}

GhostCommand GhostHarmonySelector::tick(std::int64_t sample) noexcept {
    if (lastTick_ >= 0 && (sample <= lastTick_ || sample - lastTick_ != 1)) {
        if (vocalTimestamp_ != sample) {
            vocalUntil_ = -1;
        }
        if (contextTimestamp_ != sample) {
            contextUntil_ = -1;
        }
        withdraw();
    }
    lastTick_ = sample;
    if (sustain_ == 0 || sample < 0 || sample < vocalTimestamp_ || sample < contextTimestamp_ ||
        sample >= vocalUntil_ || sample >= contextUntil_) {
        withdraw();
        return {};
    }
    if (firstStable_ < 0) {
        firstStable_ = sample;
    }
    if (sample - firstStable_ < sustain_) {
        return {};
    }
    if (dirty_) {
        const bool unchanged = vocalMidi_ == previousVocal_ && bassMidi_ == previousBass_;
        selected_ = choose(vocalMidi_, bassMidi_, keyRoot_, scale_, config_.allowSixths,
                           unchanged ? selected_ : GhostCandidate{}, config_.intervalMask);
        previousVocal_ = vocalMidi_;
        previousBass_ = bassMidi_;
        dirty_ = false;
    }
    if (selected_.midi < 0) {
        return {};
    }
    double correction = 0;
    if (config_.justIntonation) {
        const auto index = std::find(kIntervals.begin(), kIntervals.end(), selected_.interval) -
                           kIntervals.begin();
        correction = residual_ + jiCents_[index];
    }
    return {selected_, revision_, std::clamp(correction, -50.0, 50.0), envelope_};
}

} // namespace dsp::m5
