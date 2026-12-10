#include "dsp/m5/SympatheticResonator.h"

#include "HarmonicReturnsFilters.h"

#include <complex>

namespace dsp::m5 {
namespace {

constexpr double kInaudible = 1e-7;
constexpr std::array<int, 4> kIntervals{0, 7, 12, 19};
constexpr std::array<double, 4> kWeights{1.0, 0.6, 0.4, 0.25};

struct Candidate {
    int midi = -1;
    int rank = 0;
    double confidence = 0;
    double weight = 0;
};

bool higherPriority(const Candidate &a, const Candidate &b) noexcept {
    if ((a.rank == 0) != (b.rank == 0)) {
        return a.rank == 0;
    }
    if (a.confidence != b.confidence) {
        return a.confidence > b.confidence;
    }
    return a.rank != b.rank ? a.rank < b.rank : a.midi < b.midi;
}

} // namespace

bool SympatheticResonator::ModalCoefficients::design(double hz, double q, int rate,
                                                     ModalCoefficients &out) noexcept {
    if (!detail::supportedRate(rate) || !std::isfinite(hz) || !std::isfinite(q) || q < 80 ||
        q > 300 || hz < detail::midiHz(kMinMidi - .5) || hz > detail::midiHz(kMaxMidi + .5)) {
        return false;
    }
    const double theta = 2 * std::numbers::pi * hz / rate;
    const double radius = std::exp(-theta / (2 * q));
    const double a1 = -2 * radius * std::cos(theta);
    const double a2 = radius * radius;
    const auto z = std::polar(1.0, -theta);
    // Factor the denominator to avoid cancellation close to the low-frequency pole.
    const double numerator = (1 - radius) * std::abs(1.0 - radius * z * z);
    const double k = numerator / std::abs(1.0 - z * z);
    if (!(radius > 0 && radius < 1 && std::isfinite(k) && k > 0)) {
        return false;
    }
    out = {k, a1, a2};
    return true;
}

double SympatheticResonator::ModalState::tick(double x, const ModalCoefficients &c) noexcept {
    const double y = detail::quietZero(c.k * (x - x2) - c.a1 * y1 - c.a2 * y2);
    x2 = x1;
    x1 = x;
    y2 = y1;
    y1 = y;
    return y;
}

bool SympatheticResonator::prepare(const Config &config) noexcept {
    if (config.maxVoices < 4 || config.maxVoices > 8 || !std::isfinite(config.wetGainDb) ||
        config.wetGainDb < -60 || config.wetGainDb > -12 || !std::isfinite(config.modeCents) ||
        std::abs(config.modeCents) > 50) {
        return false;
    }
    decltype(bank_) bank{};
    for (int midi = kMinMidi; midi <= kMaxMidi; ++midi) {
        if (!ModalCoefficients::design(detail::midiHz(midi + config.modeCents / 100), config.q,
                                       config.sampleRate, bank[midi - kMinMidi])) {
            return false;
        }
    }
    config_ = config;
    bank_ = bank;
    hpf_ = detail::butterworth(120, config.sampleRate, true);
    attack_ = std::exp(std::log(0.05) / (config.sampleRate * .030));
    release_ = std::exp(std::log(0.001) / (config.sampleRate * .400));
    gain_ = detail::preparedWetGain(config.wetGainDb);
    bypassSamples_ = config.sampleRate / 50;
    prepared_ = true;
    enabled_ = config.enabled;
    reset();
    return true;
}

void SympatheticResonator::reset() noexcept {
    active_ = {};
    retiring_ = {};
    desired_ = {};
    hpfState_ = {};
    bypassPhase_ = prepared_ && enabled_ ? bypassSamples_ : 0;
    pending_ = false;
}

void SympatheticResonator::setRevision(std::uint64_t revision) noexcept {
    if (revision_ != revision) {
        revision_ = revision;
        desired_ = {};
        reconcile();
    }
}

void SympatheticResonator::updateContext(const HarmonicContextFrame &frame,
                                         std::int64_t sample) noexcept {
    desired_ = {};
    if (!prepared_ || revision_ == 0 || frame.revision != revision_ || sample < 0 ||
        frame.frameIndex > sample || frame.activeNoteCount > frame.activeNotes.size() ||
        !(frame.validFlags & HarmonicContextFrame::ValidActiveNotes)) {
        reconcile();
        return;
    }
    std::array<Candidate, kMaxVoices * kIntervals.size()> candidates{};
    std::size_t count = 0;
    for (std::size_t i = 0; i < frame.activeNoteCount; ++i) {
        const auto &note = frame.activeNotes[i];
        if (note.midiNote < 0 || note.midiNote > kMaxMidi || note.startSample > sample ||
            note.endSample <= sample || !(note.confidence > 0 && note.confidence <= 1)) {
            continue;
        }
        for (std::size_t h = 0; h < kIntervals.size(); ++h) {
            const int midi = note.midiNote + kIntervals[h];
            if (midi < kMinMidi || midi > kMaxMidi) {
                continue;
            }
            const Candidate next{midi, static_cast<int>(h), note.confidence,
                                 kWeights[h] * note.confidence};
            bool duplicate = false;
            for (std::size_t j = 0; j < count; ++j) {
                auto &existing = candidates[j];
                if (existing.midi == midi) {
                    const double strongest = std::max(existing.weight, next.weight);
                    if (higherPriority(next, existing)) {
                        existing = next;
                    }
                    existing.weight = strongest;
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate) {
                candidates[count++] = next;
            }
        }
    }
    const auto size = std::min(count, static_cast<std::size_t>(config_.maxVoices));
    double sum = 0;
    for (std::size_t i = 0; i < size; ++i) {
        std::size_t best = i;
        for (std::size_t j = i + 1; j < count; ++j) {
            if (higherPriority(candidates[j], candidates[best])) {
                best = j;
            }
        }
        std::swap(candidates[i], candidates[best]);
        const auto &selected = candidates[i];
        desired_[i] = {selected.midi, 0, selected.weight, true};
        sum += selected.weight;
    }
    for (auto &selected : desired_) {
        selected.target /= std::max(1.0, sum);
    }
    reconcile();
}

void SympatheticResonator::reconcile() noexcept {
    pending_ = false;
    for (auto &voice : active_) {
        if (voice.mode.midi < 0) {
            continue;
        }
        const auto matching = std::find_if(desired_.begin(), desired_.end(), [&](const Mode &mode) {
            return mode.midi == voice.mode.midi;
        });
        if (matching != desired_.end()) {
            voice.mode.target = matching->target;
            voice.mode.feeding = true;
            continue;
        }
        voice.mode.feeding = false;
        if (voice.mode.weight == 0) {
            voice = {};
            continue;
        }
        const auto freeSlot =
            std::find_if(retiring_.begin(), retiring_.end(),
                         [](const Voice &retired) { return retired.mode.midi < 0; });
        if (freeSlot != retiring_.end()) {
            *freeSlot = voice;
            freeSlot->mode.target = 0;
            voice = {};
        } else {
            voice.mode.target = 0;
            pending_ = true;
        }
    }
    for (const auto &mode : desired_) {
        if (mode.midi < 0 || std::any_of(active_.begin(), active_.end(), [&](const Voice &voice) {
                return voice.mode.midi == mode.midi;
            })) {
            continue;
        }
        const auto freeSlot = std::find_if(active_.begin(), active_.begin() + config_.maxVoices,
                                           [](const Voice &voice) { return voice.mode.midi < 0; });
        if (freeSlot != active_.begin() + config_.maxVoices) {
            freeSlot->mode = mode;
        } else {
            pending_ = true;
        }
    }
}

void SympatheticResonator::process(const float *vocalLeft, const float *vocalRight, float *wetLeft,
                                   float *wetRight, std::size_t frames) noexcept {
    if (!prepared_) {
        std::fill_n(wetLeft, frames, 0.0f);
        std::fill_n(wetRight, frames, 0.0f);
        return;
    }
    for (std::size_t i = 0; i < frames; ++i) {
        const auto clean = [](float sample) { return std::isfinite(sample) ? sample : 0.0f; };
        const double left = detail::filter(clean(vocalLeft[i]), hpf_, hpfState_[0]);
        const double right = detail::filter(clean(vocalRight[i]), hpf_, hpfState_[1]);
        double sumL = 0;
        double sumR = 0;
        double weightSum = 0;
        bool slotFreed = false;
        const auto render = [&](Voice &voice, bool retirement) {
            auto &mode = voice.mode;
            if (mode.midi < 0) {
                return;
            }
            const auto &coefficients = bank_[mode.midi - kMinMidi];
            const auto outputL = voice.state[0].tick(mode.feeding ? left : 0.0, coefficients);
            const auto outputR = voice.state[1].tick(mode.feeding ? right : 0.0, coefficients);
            sumL += mode.weight * outputL;
            sumR += mode.weight * outputR;
            weightSum += mode.weight;
            mode.weight = retirement ? mode.weight * release_
                                     : mode.target + attack_ * (mode.weight - mode.target);
            if (!mode.feeding && mode.weight < kInaudible) {
                const auto historyPeak = [&](const ModalState &s) {
                    return std::max({std::abs(s.y1), std::abs(s.y2),
                                     coefficients.k * std::abs(s.x1),
                                     coefficients.k * std::abs(s.x2)});
                };
                // Includes the outstanding feedforward taps in the two-pole tail bound.
                const double peak =
                    std::max(historyPeak(voice.state[0]), historyPeak(voice.state[1]));
                if (peak * mode.weight * 1024 < kInaudible) {
                    voice = {};
                    slotFreed = true;
                }
            }
        };
        for (auto &voice : active_) {
            render(voice, false);
        }
        for (auto &voice : retiring_) {
            render(voice, true);
        }
        const double norm = std::max(1.0, weightSum);
        const double scale = gain_ * detail::bypassGain(enabled_, bypassPhase_, bypassSamples_);
        const auto output = [&](double sum) {
            if (scale == 0 || sum == 0) {
                return 0.0f;
            }
            const double x = sum / norm;
            return static_cast<float>(scale * (x / (1 + std::abs(x))));
        };
        wetLeft[i] = output(sumL);
        wetRight[i] = output(sumR);
        if (slotFreed && pending_) {
            reconcile();
        }
    }
}

SympatheticResonator::Diagnostics SympatheticResonator::diagnostics() const noexcept {
    Diagnostics result{};
    for (std::size_t i = 0; i < active_.size(); ++i) {
        result.active[i] = active_[i].mode;
        result.retiring[i] = retiring_[i].mode;
    }
    result.bypass = static_cast<double>(bypassPhase_) / bypassSamples_;
    return result;
}

} // namespace dsp::m5
