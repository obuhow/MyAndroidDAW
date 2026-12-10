#include "dsp/m5/Glue.h"

#include "M5BreathGlueShared.h"

namespace dsp::m5 {
namespace {
using namespace breath_glue;

bool valid(const GlueConfig &c) noexcept {
    return supported(c.sampleRate) && c.oversampling == PolyphaseOversampler::factor &&
           within(c.driveDb, 0, 12) && within(c.bias, 0, .3) && within(c.mix, 0, 1);
}
} // namespace

bool GlueDcBlocker::prepare(int sampleRate) noexcept {
    if (!supported(sampleRate)) {
        return false;
    }
    pole_ = std::exp(-2 * std::numbers::pi * 20 / sampleRate);
    gain_ = (1 + pole_) / 2;
    reset();
    return true;
}

double GlueDcBlocker::tick(double input) noexcept {
    constexpr double limit = std::numeric_limits<float>::max();
    input = std::isfinite(input) ? std::clamp(input, -limit, limit) : 0;
    output_ = quiet(gain_ * (input - input_) + pole_ * output_);
    input_ = input;
    return output_;
}

bool Glue::prepare(const GlueConfig &c) noexcept {
    if (!valid(c)) {
        return false;
    }
    config_ = c;
    rampSamples_ = c.sampleRate / 50;
    latency_ = c.enabled ? PolyphaseOversampler::latencySamples() : 0;
    for (std::size_t i = 0; i < tanh_.size(); ++i) {
        tanh_[i] = std::tanh(static_cast<double>(i) / 1024);
    }
    prepareDb(driveTable_, 12);
    for (int ch = 0; ch < 2; ++ch) {
        oversamplers_[ch].prepare();
        dc_[ch].prepare(c.sampleRate);
    }
    bypassed_ = false;
    reset();
    return true;
}

bool Glue::setConfig(const GlueConfig &c) noexcept {
    if (!rampSamples_ || c.sampleRate != config_.sampleRate || c.enabled != config_.enabled ||
        !valid(c)) {
        return false;
    }
    config_ = c;
    refreshTargets();
    return true;
}

void Glue::refreshTargets() noexcept {
    drive_.set(lookup(driveTable_, config_.driveDb * ((driveTable_.size() - 1) / 12.0)),
               rampSamples_);
    bias_.set(config_.bias, rampSamples_);
    mix_.set(bypassed_ ? 0 : config_.mix, rampSamples_);
}

void Glue::setBypassed(bool bypassed) noexcept {
    if (rampSamples_) {
        bypassed_ = bypassed;
        refreshTargets();
    }
}

void Glue::reset() noexcept {
    dry_ = {};
    cursor_ = 0;
    for (int ch = 0; ch < 2; ++ch) {
        oversamplers_[ch].reset();
        dc_[ch].reset();
    }
    drive_.reset(lookup(driveTable_, config_.driveDb * ((driveTable_.size() - 1) / 12.0)));
    bias_.reset(config_.bias);
    mix_.reset(bypassed_ ? 0 : config_.mix);
}

double Glue::tanhLookup(double u) const noexcept {
    const double magnitude = std::abs(u);
    return std::copysign(magnitude >= 8 ? 1 : lookup(tanh_, magnitude * 1024), u);
}

double Glue::shape(double input, double drive, double bias, double offset,
                   double scale) const noexcept {
    const double y = (tanhLookup(drive * input + bias) - offset) * scale;
    return std::clamp(y, -1.0, 1.0);
}

double Glue::transfer(float input) const noexcept {
    const double offset = tanhLookup(bias_.value);
    return shape(pcm(input), drive_.value, bias_.value, offset, 1 / (1 + std::abs(offset)));
}

double Glue::protect(double x) noexcept {
    const double magnitude = std::abs(x);
    if (magnitude <= .90) {
        return x;
    }
    return std::copysign(.99 - .0081 / (magnitude - .81), x);
}

void Glue::process(const float *inL, const float *inR, float *outL, float *outR,
                   std::size_t frames) noexcept {
    for (std::size_t i = 0; i < frames; ++i) {
        const float input[]{static_cast<float>(pcm(inL[i])), static_cast<float>(pcm(inR[i]))};
        if (!latency_) {
            outL[i] = input[0];
            outR[i] = input[1];
            continue;
        }
        const double drive = drive_.tick(), bias = bias_.tick(),
                     mix = std::clamp(mix_.tick(), 0.0, 1.0);
        const double offset = tanhLookup(bias), scale = 1 / (1 + std::abs(offset));
        float *const outputs[]{outL + i, outR + i};
        for (int ch = 0; ch < 2; ++ch) {
            auto &os = oversamplers_[ch];
            auto phases = os.upsample(input[ch]);
            for (auto &sample : phases) {
                sample = shape(sample, drive, bias, offset, scale);
            }
            const double wet = protect(dc_[ch].tick(os.downsample(phases)));
            const float aligned = dry_[ch][cursor_];
            dry_[ch][cursor_] = input[ch];
            *outputs[ch] =
                mix == 0 ? aligned
                         : static_cast<float>(std::lerp(static_cast<double>(aligned), wet, mix));
        }
        cursor_ = cursor_ + 1 == latency_ ? 0 : cursor_ + 1;
    }
}
} // namespace dsp::m5
