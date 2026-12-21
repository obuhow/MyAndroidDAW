#include "dsp/m5/MicroTunerControl.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace dsp::m5 {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr std::int64_t kHoldMsSamples = 4800;         // 100 ms @ 48k
constexpr std::int64_t kFullInvalidMsSamples = 48000; // 1 s
constexpr double kDecayTauSec = 0.150;
constexpr double kSmoothTauSec = 0.020;
} // namespace

MicroTunerControl::MicroTunerControl(const MicroTunerControlConfig &cfg) noexcept {
    setConfig(cfg);
    reset();
}

void MicroTunerControl::setConfig(const MicroTunerControlConfig &cfg) noexcept {
    const auto previous = cfg_.authored;
    cfg_ = cfg;
    if (cfg_.sampleRate <= 0)
        cfg_.sampleRate = 48000;
    if (cfg_.hopSize <= 0)
        cfg_.hopSize = 512;
    if (cfg_.authored) {
        cfg_.follow = std::isfinite(cfg_.follow) ? std::clamp(cfg_.follow, 0.0, 1.0) : 0.0;
        auto &command = *cfg_.authored;
        if (!std::isfinite(command.slewCentsPerSec) || command.slewCentsPerSec <= 0.0)
            command.slewCentsPerSec = 40.0;
        command.fusionCents =
            std::isfinite(command.fusionCents) ? std::clamp(command.fusionCents, 0.0, 12.0) : 0.0;
        command.maxShiftCents = std::isfinite(command.maxShiftCents)
                                    ? std::clamp(command.maxShiftCents, 0.0, 50.0)
                                    : 50.0;
        if (!previous) {
            fusionCents_ = command.fusionCents;
            fusionSamplesLeft_ = 0;
        } else if (previous->fusionCents != command.fusionCents) {
            fusionSamplesLeft_ = std::max(1, cfg_.sampleRate / 10);
            fusionStep_ = (command.fusionCents - fusionCents_) / fusionSamplesLeft_;
        }
    }
    Fc_ = static_cast<double>(cfg_.sampleRate) / static_cast<double>(cfg_.hopSize);
    configureFilter();
    smoothCoeff_ = std::exp(-1.0 / (static_cast<double>(cfg_.sampleRate) * kSmoothTauSec));
}

void MicroTunerControl::configureFilter() noexcept {
    const double fc = 0.5;
    const double Q = 1.0 / std::sqrt(2.0);
    const double omega = 2.0 * kPi * fc / Fc_;
    const double alpha = std::sin(omega) / (2.0 * Q);
    const double cosw = std::cos(omega);
    const double b0 = (1.0 - cosw) / 2.0;
    const double b1 = 1.0 - cosw;
    const double b2 = b0;
    const double a0 = 1.0 + alpha;
    const double a1 = -2.0 * cosw;
    const double a2 = 1.0 - alpha;
    b0_ = b0 / a0;
    b1_ = b1 / a0;
    b2_ = b2 / a0;
    a1_ = a1 / a0;
    a2_ = a2 / a0;
}

void MicroTunerControl::reset() noexcept {
    hasPrevUnwrapped_ = false;
    prevUnwrapped_ = 0.0;
    lastValid_ = false;
    prevMidiNote_ = -1;
    hasPrevMidi_ = false;
    consecutiveValid_ = 0;
    acquired_ = false;
    histCount_ = 0;
    histPos_ = 0;
    for (auto &h : hist_)
        h = 0.0;
    x1_ = x2_ = y1_ = y2_ = 0.0;
    filterInit_ = false;
    filteredResidual_ = 0.0;
    slewedResidual_ = 0.0;
    justIntonationCents_ = 0.0;
    fusionCents_ = cfg_.authored ? cfg_.authored->fusionCents : 0.0;
    fusionSamplesLeft_ = 0;
    targetCents_ = 0.0;
    invalidActive_ = false;
    invalidStartSample_ = 0;
    holdTarget_ = 0.0;
    hasHoldTarget_ = false;
    commandCents_ = 0.0;
}

bool MicroTunerControl::pitchValid(const ModulationFrame &frame) const noexcept {
    if (!(frame.validFlags & ModulationFrame::ValidPitch))
        return false;
    if (!frame.voiced)
        return false;
    if (!std::isfinite(frame.freqHz))
        return false;
    if (!std::isfinite(frame.pitchConfidence))
        return false;
    if (frame.pitchConfidence < cfg_.confidenceThreshold)
        return false;
    if (frame.freqHz < cfg_.minFreqHz || frame.freqHz > cfg_.maxFreqHz)
        return false;
    return true;
}

double MicroTunerControl::computeResidual(const ModulationFrame &frame) const noexcept {
    const double f0 = static_cast<double>(frame.freqHz);
    const double p = 69.0 + 12.0 * std::log2(f0 / 440.0);
    const double midi = std::floor(p + 0.5);
    return 100.0 * (p - midi);
}

void MicroTunerControl::pushHistory(double r) noexcept {
    if (histCount_ < kHistSize) {
        hist_[histCount_++] = r;
    } else {
        hist_[histPos_] = r;
        histPos_ = (histPos_ + 1) % kHistSize;
    }
}

double MicroTunerControl::medianHistory() const noexcept {
    if (histCount_ == 0)
        return 0.0;
    std::array<double, kHistSize> tmp{};
    for (std::size_t i = 0; i < histCount_; ++i) {
        // reconstruct order: if wrapped, oldest at histPos_
        std::size_t idx = (histCount_ < kHistSize) ? i : (histPos_ + i) % kHistSize;
        tmp[i] = hist_[idx];
    }
    // insertion sort
    for (std::size_t i = 1; i < histCount_; ++i) {
        double key = tmp[i];
        std::size_t j = i;
        while (j > 0 && tmp[j - 1] > key) {
            tmp[j] = tmp[j - 1];
            --j;
        }
        tmp[j] = key;
    }
    if (histCount_ % 2 == 1) {
        return tmp[histCount_ / 2];
    } else {
        return 0.5 * (tmp[histCount_ / 2 - 1] + tmp[histCount_ / 2]);
    }
}

void MicroTunerControl::initFilter(double value) noexcept {
    // Initialize biquad state so constant input `value` yields `value`.
    x1_ = value;
    x2_ = value;
    y1_ = value;
    y2_ = value;
    filterInit_ = true;
    filteredResidual_ = value;
}

void MicroTunerControl::update(const ModulationFrame &frame) noexcept {
    update(frame, frame.frameIndex);
}

void MicroTunerControl::update(const ModulationFrame &frame, std::int64_t effectiveSample,
                               double justIntonationCents) noexcept {
    const bool valid = pitchValid(frame);
    lastValid_ = valid;

    if (valid) {
        // Invalid segment ends.
        if (invalidActive_) {
            const std::int64_t dur = effectiveSample - invalidStartSample_;
            if (dur >= kFullInvalidMsSamples) {
                // long invalid already handled; reset unwrap
                hasPrevUnwrapped_ = false;
            }
            invalidActive_ = false;
        }

        const double w = computeResidual(frame);
        // Unwrap.
        double unwrapped = w;
        if (hasPrevUnwrapped_) {
            if (hasPrevMidi_ && frame.midiNote != prevMidiNote_) {
                // Genuine note transition: re-anchor.
                unwrapped = w;
                hasPrevUnwrapped_ = true;
                prevUnwrapped_ = unwrapped;
            } else {
                const double m = std::round((prevUnwrapped_ - w) / 100.0);
                unwrapped = w + 100.0 * m;
                prevUnwrapped_ = unwrapped;
            }
        } else {
            hasPrevUnwrapped_ = true;
            prevUnwrapped_ = unwrapped;
        }
        prevMidiNote_ = frame.midiNote;
        hasPrevMidi_ = true;

        // Acquisition.
        if (!acquired_)
            ++consecutiveValid_;
        const bool acquiring = consecutiveValid_ == 3 && !acquired_;
        if (acquiring) {
            acquired_ = true;
            // Initialize filter from first acquired robust residual.
            histCount_ = 0;
            histPos_ = 0;
            pushHistory(unwrapped);
            initFilter(unwrapped);
            slewedResidual_ = std::clamp(unwrapped, -50.0, 50.0);
        } else if (acquired_) {
            pushHistory(unwrapped);
            const double med = medianHistory();
            // Butterworth step.
            const double x0 = med;
            const double y0 = b0_ * x0 + b1_ * x1_ + b2_ * x2_ - a1_ * y1_ - a2_ * y2_;
            x2_ = x1_;
            x1_ = x0;
            y2_ = y1_;
            y1_ = y0;
            filteredResidual_ = y0;
        } else {
            // Not yet acquired; accumulate history but no filter.
            pushHistory(unwrapped);
        }

        if (cfg_.authored) {
            justIntonationCents_ = std::isfinite(justIntonationCents) ? justIntonationCents : 0.0;
            targetCents_ = authoredTarget();
            if (acquiring)
                commandCents_ = targetCents_;
            return;
        }
        // Target cents.
        double fr = filteredResidual_;
        if (!acquired_)
            fr = 0.0;
        if (fr > 50.0)
            fr = 50.0;
        if (fr < -50.0)
            fr = -50.0;
        targetCents_ = fr * cfg_.follow;
        if (acquiring) {
            commandCents_ = targetCents_;
        }
        hasHoldTarget_ = true;
        holdTarget_ = filteredResidual_;
    } else {
        // Invalid pitch.
        if (!invalidActive_) {
            invalidActive_ = true;
            invalidStartSample_ = effectiveSample;
            holdTarget_ = acquired_ ? (cfg_.authored ? targetCents_ : filteredResidual_) : 0.0;
            hasHoldTarget_ = acquired_;
        }
        const std::int64_t elapsed = effectiveSample - invalidStartSample_;
        if (elapsed >= kFullInvalidMsSamples) {
            // After 1s: target exactly zero, reset history.
            targetCents_ = 0.0;
            filteredResidual_ = 0.0;
            acquired_ = false;
            consecutiveValid_ = 0;
            histCount_ = 0;
            histPos_ = 0;
            hasPrevUnwrapped_ = false;
            prevUnwrapped_ = 0.0;
            // reset filter state
            x1_ = x2_ = y1_ = y2_ = 0.0;
            filterInit_ = false;
        } else if (cfg_.authored) {
            const double seconds =
                static_cast<double>(std::max<std::int64_t>(0, elapsed - kHoldMsSamples)) /
                cfg_.sampleRate;
            targetCents_ = holdTarget_ * std::exp(-seconds / kDecayTauSec);
        } else if (elapsed <= kHoldMsSamples) {
            if (hasHoldTarget_)
                targetCents_ = holdTarget_ * cfg_.follow;
            else
                targetCents_ = 0.0;
            // clamp
            if (targetCents_ > 50.0)
                targetCents_ = 50.0;
            if (targetCents_ < -50.0)
                targetCents_ = -50.0;
        } else {
            const double t = static_cast<double>(elapsed - kHoldMsSamples) /
                             static_cast<double>(cfg_.sampleRate);
            const double decay = std::exp(-t / kDecayTauSec);
            double v = hasHoldTarget_ ? holdTarget_ * decay : 0.0;
            if (v > 50.0)
                v = 50.0;
            if (v < -50.0)
                v = -50.0;
            targetCents_ = v * cfg_.follow;
        }
        // Clamp target.
        if (targetCents_ > 50.0)
            targetCents_ = 50.0;
        if (targetCents_ < -50.0)
            targetCents_ = -50.0;
    }
}

double MicroTunerControl::authoredTarget() const noexcept {
    if (!acquired_)
        return 0.0;
    const auto limit = cfg_.authored->maxShiftCents;
    return std::clamp(slewedResidual_ + fusionCents_ + justIntonationCents_, -limit, limit) *
           cfg_.follow;
}

double MicroTunerControl::tick() noexcept {
    double limit = 50.0;
    if (cfg_.authored) {
        if (fusionSamplesLeft_ > 0) {
            fusionCents_ += fusionStep_;
            if (--fusionSamplesLeft_ == 0)
                fusionCents_ = cfg_.authored->fusionCents;
        }
        if (acquired_ && lastValid_) {
            const auto step = cfg_.authored->slewCentsPerSec / cfg_.sampleRate;
            const auto residual = std::clamp(filteredResidual_, -50.0, 50.0);
            slewedResidual_ += std::clamp(residual - slewedResidual_, -step, step);
            targetCents_ = authoredTarget();
        }
        limit = cfg_.authored->maxShiftCents * cfg_.follow;
    }
    commandCents_ = smoothCoeff_ * commandCents_ + (1.0 - smoothCoeff_) * targetCents_;
    commandCents_ = std::clamp(commandCents_, -limit, limit);
    return commandCents_;
}

void MicroTunerControl::tickBlock(std::size_t frames, double *outCents) noexcept {
    for (std::size_t i = 0; i < frames; ++i) {
        double v = tick();
        if (outCents)
            outCents[i] = v;
    }
}

double MicroTunerControl::pitchRatio() const noexcept { return std::exp2(commandCents_ / 1200.0); }

} // namespace dsp::m5
