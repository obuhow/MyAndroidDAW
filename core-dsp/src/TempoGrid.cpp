#include "dsp/TempoGrid.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace dsp {

namespace {

constexpr double kDefaultSampleRate = 48000.0;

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

std::int64_t roundToFrame(double frame) noexcept {
    if (!(frame > 0.0)) {
        return 0;
    }
    if (!std::isfinite(frame) ||
        frame >= static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
        return std::numeric_limits<std::int64_t>::max();
    }
    return std::llround(frame);
}

} // namespace

TempoGrid::TempoGrid(double sampleRate, double bpm, TimeSignature sig) noexcept
    : sampleRate_(sanitizeSampleRate(sampleRate)), bpm_(sanitizeBpm(bpm)),
      timeSignature_(sanitizeTimeSignature(sig)) {}

void TempoGrid::setSampleRate(double sampleRate) noexcept {
    sampleRate_ = sanitizeSampleRate(sampleRate);
}

void TempoGrid::setBpm(double bpm) noexcept { bpm_ = sanitizeBpm(bpm); }

void TempoGrid::setTimeSignature(TimeSignature sig) noexcept {
    timeSignature_ = sanitizeTimeSignature(sig);
}

double TempoGrid::sampleRate() const noexcept { return sampleRate_; }

double TempoGrid::bpm() const noexcept { return bpm_; }

TimeSignature TempoGrid::timeSignature() const noexcept { return timeSignature_; }

double TempoGrid::framesPerBeat() const noexcept {
    return (sampleRate_ * 60.0 / bpm_) * (4.0 / static_cast<double>(timeSignature_.denominator));
}

double TempoGrid::framesPerBar() const noexcept {
    return framesPerBeat() * static_cast<double>(timeSignature_.numerator);
}

BarBeatTick TempoGrid::frameToBarBeatTick(std::int64_t frame) const noexcept {
    if (frame <= 0) {
        return {};
    }

    const double totalTicks =
        static_cast<double>(frame) * static_cast<double>(kTicksPerBeat) / framesPerBeat();
    const double ticksPerBar =
        static_cast<double>(kTicksPerBeat) * static_cast<double>(timeSignature_.numerator);
    const double barIndex = std::floor(totalTicks / ticksPerBar);
    const double tickWithinBar = totalTicks - barIndex * ticksPerBar;
    const auto roundedTickWithinBar = std::llround(tickWithinBar);
    const auto numerator = static_cast<std::int64_t>(timeSignature_.numerator);
    const auto ticksPerBarInt = static_cast<std::int64_t>(kTicksPerBeat) * numerator;

    std::int64_t bar = static_cast<std::int64_t>(barIndex) + 1;
    std::int64_t tickInBar = roundedTickWithinBar;
    if (tickInBar >= ticksPerBarInt) {
        ++bar;
        tickInBar = 0;
    }

    return {bar, static_cast<std::int32_t>(tickInBar / kTicksPerBeat) + 1,
            static_cast<std::int32_t>(tickInBar % kTicksPerBeat)};
}

std::int64_t TempoGrid::barBeatTickToFrame(BarBeatTick pos) const noexcept {
    if (pos.bar < 1 || pos.beat < 1) {
        return 0;
    }

    const auto tick = std::clamp(pos.tick, 0, kTicksPerBeat - 1);
    const double beats =
        static_cast<double>(pos.bar - 1) * static_cast<double>(timeSignature_.numerator) +
        static_cast<double>(pos.beat - 1);
    const double beatsAndTicks =
        beats + static_cast<double>(tick) / static_cast<double>(kTicksPerBeat);
    return roundToFrame(beatsAndTicks * framesPerBeat());
}

std::int64_t TempoGrid::snapFrame(std::int64_t frame, SnapDivision division) const noexcept {
    if (frame <= 0) {
        return 0;
    }

    double gridFrames = framesPerBeat();
    switch (division) {
    case SnapDivision::Bar:
        gridFrames = framesPerBar();
        break;
    case SnapDivision::Beat:
        break;
    case SnapDivision::HalfBeat:
        gridFrames *= 0.5;
        break;
    case SnapDivision::QuarterBeat:
        gridFrames *= 0.25;
        break;
    }

    const double snapped = std::round(static_cast<double>(frame) / gridFrames) * gridFrames;
    return roundToFrame(snapped);
}

} // namespace dsp
