#include "dsp/m5/GhostHarmony.h"

#include "HarmonicReturnsFilters.h"

namespace dsp::m5 {
namespace {

constexpr int kLowestMidi = 48;
constexpr int kHighestMidi = 84;
constexpr double kQuiet = 1e-7;
constexpr double kCentsStep = .25;

double interpolate(const auto &values, double position) noexcept {
    const auto index = std::min(static_cast<std::size_t>(position), values.size() - 2);
    const double fraction = position - index;
    return values[index] + fraction * (values[index + 1] - values[index]);
}

} // namespace

bool GhostHarmony::prepare(const Config &config) noexcept {
    if (!detail::supportedRate(config.sampleRate) || !std::isfinite(config.levelDb) ||
        config.levelDb < -30 || config.levelDb > -24 || !std::isfinite(config.releaseMs) ||
        config.releaseMs < 400 || config.releaseMs > 800 ||
        !(config.lpfHz >= 2500 && config.lpfHz <= 4000)) {
        return false;
    }
    for (int i = 0; i < kSineEntries; ++i) {
        sine_[i] = std::sin(2 * std::numbers::pi * i / kSineEntries);
    }
    sine_.back() = 0;
    for (std::size_t i = 0; i < centsRatios_.size(); ++i) {
        centsRatios_[i] = std::exp2((i * kCentsStep - 50) / 1200.0);
    }
    for (int midi = kLowestMidi; midi <= kHighestMidi; ++midi) {
        midiSteps_[midi - kLowestMidi] = detail::midiHz(midi) / config.sampleRate;
    }
    for (std::size_t i = 0; i < limiter_.size(); ++i) {
        const double u = static_cast<double>(i) / (limiter_.size() - 1);
        // u = |x|/(1+|x|). Evaluate x/(1+x^8)^(1/8) without unbounded table arguments.
        const double normalization = std::pow(std::pow(u, 8) + std::pow(1 - u, 8), .125);
        limiter_[i] = std::min(1.0, u / normalization);
    }
    hpf_ = detail::butterworth(200, config.sampleRate, true);
    lpf_ = detail::butterworth(config.lpfHz, config.sampleRate, false);
    attack_ = std::exp(std::log(.05) / (.150 * config.sampleRate));
    release_ = std::exp(std::log(.001) / (config.releaseMs * .001 * config.sampleRate));
    gain_ = detail::preparedWetGain(config.levelDb);
    bypassSamples_ = config.sampleRate / 50;
    enabled_ = config.enabled;
    prepared_ = true;
    reset();
    return true;
}

void GhostHarmony::reset() noexcept {
    voices_ = {};
    active_ = -1;
    hpfState_ = {};
    lpfState_ = {};
    bypassPhase_ = prepared_ && enabled_ ? bypassSamples_ : 0;
}

void GhostHarmony::setRevision(std::uint64_t revision) noexcept {
    if (revision != revision_) {
        revision_ = revision;
        for (auto &voice : voices_) {
            voice.target = 0;
        }
        // Keep both phase histories, but never promote a stale oscillator.
        active_ = -1;
    }
}

void GhostHarmony::accept(const GhostCommand &command) noexcept {
    const int midi = command.candidate.midi;
    if (revision_ == 0 || command.revision != revision_ || midi < kLowestMidi ||
        midi > kHighestMidi || !std::isfinite(command.envelope) ||
        !std::isfinite(command.correctionCents) || command.envelope <= 0) {
        if (active_ >= 0) {
            voices_[active_].target = 0;
        }
        return;
    }
    if (active_ < 0 || voices_[active_].status.midi != midi) {
        if (active_ >= 0) {
            voices_[active_].target = 0;
        }
        const int free = voices_[0].status.midi < 0 ? 0 : (voices_[1].status.midi < 0 ? 1 : -1);
        if (free < 0) {
            return;
        }
        active_ = free;
        voices_[active_].status.midi = midi;
    }
    auto &voice = voices_[active_];
    voice.target = std::min(1.0, static_cast<double>(command.envelope));
    const double cents = std::clamp(command.correctionCents, -50.0, 50.0);
    voice.phaseStep =
        midiSteps_[midi - kLowestMidi] * interpolate(centsRatios_, (cents + 50) / kCentsStep);
}

double GhostHarmony::sampleSine(double phase) const noexcept {
    return interpolate(sine_, (phase - static_cast<int>(phase)) * kSineEntries);
}

double GhostHarmony::render(Oscillator &voice, bool retiring) const noexcept {
    if (voice.status.midi < 0) {
        return 0;
    }
    const double phase = voice.status.phase;
    const double speed = voice.phaseStep;
    double sample = sampleSine(phase);
    if (speed * 2 <= .45) {
        sample += .35 * sampleSine(2 * phase);
    }
    if (speed * 3 <= .45) {
        sample += .15 * sampleSine(3 * phase);
    }
    const double y = sample * voice.status.amplitude / 1.5;
    voice.status.phase = phase + speed;
    voice.status.phase -= static_cast<int>(voice.status.phase);
    if (retiring || voice.target == 0) {
        voice.status.amplitude *= release_;
        if (voice.status.amplitude < kQuiet) {
            voice = {};
        }
    } else {
        voice.status.amplitude = voice.target + attack_ * (voice.status.amplitude - voice.target);
    }
    return y;
}

float GhostHarmony::tick(const GhostCommand &command) noexcept {
    if (!prepared_) {
        return 0;
    }
    accept(command);
    const double envelope = voices_[0].status.amplitude + voices_[1].status.amplitude;
    const double a = render(voices_[0], active_ != 0);
    const double b = render(voices_[1], active_ != 1);
    if (active_ >= 0 && voices_[active_].status.midi < 0) {
        active_ = -1;
    }
    const double sum = (a + b) / std::max(1.0, envelope);
    const double high = detail::filter(sum, hpf_, hpfState_);
    const double wet = detail::filter(high, lpf_, lpfState_);
    const double bypass = detail::bypassGain(enabled_, bypassPhase_, bypassSamples_);
    if (voices_[0].status.midi < 0 && voices_[1].status.midi < 0) {
        const auto quiet = [](double x) { return std::abs(x) < kQuiet; };
        if (std::all_of(hpfState_.begin(), hpfState_.end(), quiet) &&
            std::all_of(lpfState_.begin(), lpfState_.end(), quiet)) {
            hpfState_ = {};
            lpfState_ = {};
            return 0;
        }
    }
    if (wet == 0 || bypass == 0) {
        return 0;
    }
    const double magnitude = std::abs(wet);
    const double mapped = magnitude / (1 + magnitude);
    const double out = gain_ * bypass * interpolate(limiter_, mapped * (limiter_.size() - 1));
    return static_cast<float>(std::copysign(out, wet));
}

void GhostHarmony::process(const GhostCommand *commands, float *wetLeft, float *wetRight,
                           std::size_t frames) noexcept {
    for (std::size_t i = 0; i < frames; ++i) {
        const float value = tick(commands[i]);
        wetLeft[i] = value;
        wetRight[i] = value;
    }
}

std::array<GhostHarmony::OscillatorStatus, 2> GhostHarmony::diagnostics() const noexcept {
    return {voices_[0].status, voices_[1].status};
}

} // namespace dsp::m5
