#pragma once

#include <array>
#include <complex>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace dsp::m5 {

// Windowed stereo frame processor. Scheduling and WOLA belong to the caller.
class PhaseVocoder {
  public:
    static constexpr int kSize = 4096;
    static constexpr int kHop = 512;

    PhaseVocoder();
    // Returns the source position of a compact transient, if detected.
    std::optional<std::int64_t> loadFrame(std::span<const float> left, std::span<const float> right,
                                          std::int64_t inputStart) noexcept;
    // The bounded streaming overload receives one complete zero-padded frame.
    // The returned transient coordinate is relative to its first input sample.
    std::optional<std::int64_t> loadFrameWindow(std::span<const float> left,
                                                std::span<const float> right) noexcept;
    void synthesize(int synthesisHop, std::optional<double> transientDisplacement) noexcept;

    // Includes the synthesis window. Divide the summed samples by the summed weight.
    std::array<double, 2> sample(int index) const noexcept;
    double weight(int index) const noexcept;

  private:
    using Complex = std::complex<double>;
    static constexpr int kHalf = kSize / 2;

    void transform(std::vector<Complex> &spectrum, bool inverse) const noexcept;
    std::optional<std::int64_t> detectTransient(std::int64_t inputStart) const noexcept;

    std::vector<Complex> left_, right_, previousLeft_, previousRight_, twiddles_;
    std::vector<double> window_, powers_, correction_, propagated_, binAdvance_;
    std::vector<int> reverse_, peaks_;
};

} // namespace dsp::m5
