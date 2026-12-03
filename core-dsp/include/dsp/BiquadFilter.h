#pragma once

#include <cstddef>

namespace dsp {

enum class BiquadType { Bypass, HighPass, LowPass, LowShelf, Peaking, HighShelf, BandPass };

// Single biquad section (RBJ Audio EQ Cookbook coefficients) in Direct Form II
// Transposed topology. Keeps independent filter states for the left/right stereo
// channels plus a separate mono pair, so one instance can serve both the stereo
// and the mono path of the offline mixdown. All processing methods are strictly
// real-time safe: no allocations, no locks, no I/O, no exceptions.
class BiquadFilter final {
  public:
    BiquadFilter() noexcept = default;
    ~BiquadFilter() = default;

    BiquadFilter(const BiquadFilter &) = delete;
    BiquadFilter &operator=(const BiquadFilter &) = delete;
    BiquadFilter(BiquadFilter &&) = delete;
    BiquadFilter &operator=(BiquadFilter &&) = delete;

    // Recomputes the coefficients for the given filter type. The frequency is
    // clamped to [10 Hz, 0.45 * sampleRate] and Q to >= 0.1; non-finite
    // arguments degrade to a bit-exact bypass section.
    void configure(BiquadType type, double sampleRate, double freqHz, double q,
                   double gainDb = 0.0) noexcept;

    // Clears the filter states (the coefficients are kept).
    void reset() noexcept;

    // Processes interleaved stereo in place.
    void processStereoInPlace(float *stereoInterleaved, std::size_t numFrames) noexcept;

    // Processes a mono buffer in place (independent of the stereo states).
    void processMonoInPlace(float *mono, std::size_t numFrames) noexcept;

    // Exact analytic magnitude |H(e^{jw})| of the configured section, used for
    // drawing the EQ curve and for unit tests. Returns 1.0 for a bypass.
    double magnitudeAt(double freqHz, double sampleRate) const noexcept;

  private:
    double b0_ = 1.0;
    double b1_ = 0.0;
    double b2_ = 0.0;
    double a1_ = 0.0;
    double a2_ = 0.0;

    double z1Left_ = 0.0;
    double z2Left_ = 0.0;
    double z1Right_ = 0.0;
    double z2Right_ = 0.0;
    double z1Mono_ = 0.0;
    double z2Mono_ = 0.0;
};

} // namespace dsp
