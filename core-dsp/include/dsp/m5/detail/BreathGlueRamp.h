#pragma once

namespace dsp::m5::detail {

// Retarget from the current value, with an exact endpoint. Repeated control
// frames carrying the same target do not restart the ramp.
struct BreathGlueRamp {
    double value = 0;
    double target = 0;
    double step = 0;
    int remaining = 0;

    void reset(double v) noexcept { *this = {v, v, 0, 0}; }
    void set(double v, int samples) noexcept {
        if (target != v) {
            target = v;
            remaining = samples;
            step = (v - value) / samples;
        }
    }
    double tick() noexcept {
        if (remaining > 0) {
            value = --remaining == 0 ? target : value + step;
        }
        return value;
    }
};

} // namespace dsp::m5::detail
