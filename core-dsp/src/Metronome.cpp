#include "dsp/Metronome.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace dsp {

namespace {

constexpr double kDefaultSampleRate = 48000.0;
constexpr double kPi = 3.14159265358979323846264338327950288;
constexpr double kClickDurationSeconds = 0.020;
constexpr double kEnvelopeDecay = 5.0;
constexpr double kAccentFrequency = 1500.0;
constexpr double kWeakBeatFrequency = 1000.0;
constexpr float kWeakBeatAmplitude = 0.7F;

double sanitizeSampleRate(double sampleRate) noexcept {
    return sampleRate > 0.0 && std::isfinite(sampleRate) ? sampleRate : kDefaultSampleRate;
}

double sanitizeBpm(double bpm) noexcept {
    if (std::isnan(bpm)) {
        return kDefaultBpm;
    }
    return std::clamp(bpm, kMinBpm, kMaxBpm);
}

TimeSignature sanitizeTimeSignature(TimeSignature sig) noexcept {
    sig.numerator = std::clamp(sig.numerator, 1U, 16U);
    switch (sig.denominator) {
    case 1:
    case 2:
    case 4:
    case 8:
    case 16:
        break;
    default:
        sig.denominator = 4;
        break;
    }
    return sig;
}

std::uint64_t packTimeSignature(TimeSignature sig) noexcept {
    return (static_cast<std::uint64_t>(sig.numerator) << 32U) | sig.denominator;
}

TimeSignature unpackTimeSignature(std::uint64_t packed) noexcept {
    return {static_cast<std::uint32_t>(packed >> 32U),
            static_cast<std::uint32_t>(packed & 0xffffffffU)};
}

std::int64_t beatFrame(std::int64_t beatIndex, double framesPerBeat) noexcept {
    const double frame = static_cast<double>(beatIndex) * framesPerBeat;
    if (frame >= static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
        return std::numeric_limits<std::int64_t>::max();
    }
    return std::llround(frame);
}

} // namespace

void Metronome::setEnabled(bool enabled) noexcept {
    enabled_.store(enabled, std::memory_order_relaxed);
}

bool Metronome::isEnabled() const noexcept { return enabled_.load(std::memory_order_relaxed); }

void Metronome::setBpm(double bpm) noexcept {
    bpm_.store(sanitizeBpm(bpm), std::memory_order_relaxed);
}

double Metronome::bpm() const noexcept { return bpm_.load(std::memory_order_relaxed); }

void Metronome::setTimeSignature(TimeSignature sig) noexcept {
    timeSignature_.store(packTimeSignature(sanitizeTimeSignature(sig)), std::memory_order_relaxed);
}

TimeSignature Metronome::timeSignature() const noexcept {
    return unpackTimeSignature(timeSignature_.load(std::memory_order_relaxed));
}

void Metronome::setGain(float gain) noexcept {
    if (std::isnan(gain)) {
        gain = 0.0F;
    }
    gain_.store(std::clamp(gain, 0.0F, 1.0F), std::memory_order_relaxed);
}

float Metronome::gain() const noexcept { return gain_.load(std::memory_order_relaxed); }

void Metronome::prepare(double sampleRate) noexcept {
    sampleRate_ = sanitizeSampleRate(sampleRate);
    reset();
}

void Metronome::reset() noexcept { click_ = {}; }

void Metronome::startClick(std::int64_t beatIndex, std::uint32_t numerator) noexcept {
    const bool accented = beatIndex % static_cast<std::int64_t>(numerator) == 0;
    click_.sampleIndex = 0;
    click_.length =
        static_cast<std::uint32_t>(std::max(1.0, std::ceil(sampleRate_ * kClickDurationSeconds)));
    click_.frequency = accented ? kAccentFrequency : kWeakBeatFrequency;
    click_.amplitude = accented ? 1.0F : kWeakBeatAmplitude;
    click_.active = true;
}

void Metronome::mixIntoStereo(float *outStereoInterleaved, std::size_t numFrames,
                              std::int64_t startFrame) noexcept {
    if (!isEnabled()) {
        reset();
        return;
    }
    if (outStereoInterleaved == nullptr || numFrames == 0 || startFrame < 0) {
        return;
    }

    const auto maxFrame = std::numeric_limits<std::int64_t>::max();
    const auto availableFrames = static_cast<std::uint64_t>(maxFrame - startFrame);
    const auto processFrames = static_cast<std::size_t>(
        std::min<std::uint64_t>(static_cast<std::uint64_t>(numFrames), availableFrames));
    if (processFrames == 0) {
        return;
    }

    const double bpmSnapshot = bpm();
    const TimeSignature signatureSnapshot = timeSignature();
    const float gainSnapshot = gain();
    const double framesPerBeat = (sampleRate_ * 60.0 / bpmSnapshot) *
                                 (4.0 / static_cast<double>(signatureSnapshot.denominator));

    const double approximateBeat = std::floor(static_cast<double>(startFrame) / framesPerBeat);
    std::int64_t nextBeatIndex = 0;
    std::int64_t nextBeatFrame = 0;
    if (approximateBeat >= static_cast<double>(maxFrame)) {
        nextBeatIndex = maxFrame;
        nextBeatFrame = maxFrame;
    } else {
        nextBeatIndex = static_cast<std::int64_t>(std::max(0.0, approximateBeat));
        nextBeatFrame = beatFrame(nextBeatIndex, framesPerBeat);
        while (nextBeatFrame < startFrame && nextBeatIndex < maxFrame) {
            ++nextBeatIndex;
            nextBeatFrame = beatFrame(nextBeatIndex, framesPerBeat);
        }
    }

    for (std::size_t frame = 0; frame < processFrames; ++frame) {
        const auto absoluteFrame = startFrame + static_cast<std::int64_t>(frame);
        if (absoluteFrame == nextBeatFrame) {
            startClick(nextBeatIndex, signatureSnapshot.numerator);
            if (nextBeatIndex < maxFrame) {
                ++nextBeatIndex;
                nextBeatFrame = beatFrame(nextBeatIndex, framesPerBeat);
            }
        }

        if (!click_.active) {
            continue;
        }

        const double timeSeconds = static_cast<double>(click_.sampleIndex) / sampleRate_;
        const double envelope = std::exp(-kEnvelopeDecay * timeSeconds / kClickDurationSeconds);
        const double oscillator = std::sin(2.0 * kPi * click_.frequency * timeSeconds);
        const auto sample =
            static_cast<float>(click_.amplitude * envelope * oscillator) * gainSnapshot;
        outStereoInterleaved[2 * frame] += sample;
        outStereoInterleaved[2 * frame + 1] += sample;

        ++click_.sampleIndex;
        if (click_.sampleIndex >= click_.length) {
            click_.active = false;
        }
    }
}

} // namespace dsp
