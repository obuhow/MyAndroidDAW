#include "dsp/m5/MicroDetune.h"

#include "M5BreathGlueShared.h"

namespace dsp::m5 {
namespace {
using namespace breath_glue;

bool valid(const MicroDetuneConfig &c) noexcept {
    return supported(c.sampleRate) && within(c.amplitudeMs, 0, .20) && within(c.rateHz, .5, 8) &&
           (c.stereoPhaseDeg == 0 || c.stereoPhaseDeg == 90 || c.stereoPhaseDeg == 180);
}
} // namespace

bool MicroDetune::prepare(const MicroDetuneConfig &c) noexcept {
    if (!valid(c)) {
        return false;
    }
    config_ = c;
    rampSamples_ = c.sampleRate / 50;
    range_ = c.enabled ? .0002 * c.sampleRate : 0;
    center_ = c.enabled ? static_cast<int>(range_) + 3 : 0;
    const double bound = 1 - std::exp2(-4.0 / 1200);
    stationaryScale_ = bound * c.sampleRate / (2 * std::numbers::pi);
    slew_ = bound - 1e-12; // Allow rounding when adding a step to the delay.
    prepareSine(sine_);
    bypassed_ = false;
    reset();
    return true;
}

bool MicroDetune::setConfig(const MicroDetuneConfig &c) noexcept {
    if (!rampSamples_ || c.sampleRate != config_.sampleRate || c.enabled != config_.enabled ||
        !valid(c)) {
        return false;
    }
    config_ = c;
    refreshTargets();
    return true;
}

void MicroDetune::refreshTargets() noexcept {
    amplitude_.set(bypassed_ ? 0 : config_.amplitudeMs * config_.sampleRate / 1000, rampSamples_);
    rate_.set(config_.rateHz, rampSamples_);
    stereo_.set(config_.stereoPhaseDeg / 360, rampSamples_);
}

void MicroDetune::setBypassed(bool bypassed) noexcept {
    if (rampSamples_) {
        bypassed_ = bypassed;
        refreshTargets();
    }
}

void MicroDetune::reset() noexcept {
    phase_ = 0;
    cursor_ = 0;
    ring_ = {};
    delays_.fill(center_);
    amplitude_.reset(bypassed_ ? 0 : config_.amplitudeMs * config_.sampleRate / 1000);
    rate_.reset(config_.rateHz);
    stereo_.reset(config_.stereoPhaseDeg / 360);
}

float MicroDetune::render(int ch, double desired) noexcept {
    auto &delay = delays_[ch];
    delay += std::clamp(desired - delay, -slew_, slew_);
    const auto lag = static_cast<unsigned>(delay);
    const double f = delay - lag;
    const auto at = [&](unsigned offset) {
        return ring_[ch][(cursor_ - offset) & (bufferCapacity - 1)];
    };
    if (f == 0) {
        return at(lag);
    }
    const double a = at(lag - 1), b = at(lag), c = at(lag + 1), d = at(lag + 2);
    return toPcm(-a * f * (f - 1) * (f - 2) / 6 + b * (f + 1) * (f - 1) * (f - 2) / 2 -
                 c * (f + 1) * f * (f - 2) / 2 + d * (f + 1) * f * (f - 1) / 6);
}

void MicroDetune::process(const float *inL, const float *inR, float *outL, float *outR,
                          std::size_t frames) noexcept {
    for (std::size_t i = 0; i < frames; ++i) {
        const auto left = static_cast<float>(pcm(inL[i])), right = static_cast<float>(pcm(inR[i]));
        if (center_ == 0) {
            outL[i] = left;
            outR[i] = right;
            continue;
        }
        ring_[0][cursor_] = left;
        ring_[1][cursor_] = right;
        const double rate = rate_.tick(), offset = stereo_.tick();
        const double a =
            std::clamp(amplitude_.tick(), 0.0, std::min(range_, stationaryScale_ / rate));
        outL[i] = render(0, center_ + a * lookup(sine_, phase_ * 4096));
        outR[i] = render(1, center_ + a * lookup(sine_, wrap(phase_ + offset) * 4096));
        phase_ = wrap(phase_ + rate / config_.sampleRate);
        cursor_ = (cursor_ + 1) & (bufferCapacity - 1);
    }
}
} // namespace dsp::m5
