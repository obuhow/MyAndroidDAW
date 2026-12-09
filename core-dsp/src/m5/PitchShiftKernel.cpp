#include "dsp/m5/PitchShiftKernel.h"

#include "dsp/m5/BandlimitedResampler.h"
#include "dsp/m5/PhaseVocoder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <optional>
#include <vector>

namespace dsp::m5 {
namespace {
constexpr int kHalf = PhaseVocoder::kSize / 2;
constexpr int kRingSize = 2 * PhaseVocoder::kSize;

std::size_t indexOf(std::int64_t position) noexcept {
    return static_cast<std::size_t>(position) % kRingSize;
}

double ratio(double cents) noexcept {
    return std::isfinite(cents) ? std::exp2(std::clamp(cents, -50.0, 50.0) / 1200.0) : 1.0;
}

class TimeMap {
  public:
    TimeMap(PitchShiftKernel::Trajectory trajectory, std::int64_t length)
        : trajectory_(trajectory), length_(length), positions_(kRingSize),
          firstRatio_(ratio(trajectory.centsAt(trajectory.context, 0))), lastRatio_(firstRatio_) {}

    // Entries are retained until all covering WOLA frames and their sinc
    // support are finalized. The caller only visits recent positions.
    double at(std::int64_t source) noexcept {
        if (source < 0)
            return static_cast<double>(source) * firstRatio_;
        while (generated_ < source) {
            if (generated_ > 0 && generated_ < length_)
                lastRatio_ = ratio(trajectory_.centsAt(trajectory_.context, generated_));
            // Integrate only the deviation from identity, using Kahan summation.
            const double increment = (lastRatio_ - 1.0) - carry_;
            const double sum = deviation_ + increment;
            carry_ = (sum - deviation_) - increment;
            deviation_ = sum;
            ++generated_;
            positions_[indexOf(generated_)] = static_cast<double>(generated_) + deviation_;
        }
        return positions_[indexOf(source)];
    }

  private:
    PitchShiftKernel::Trajectory trajectory_;
    std::int64_t length_;
    std::vector<double> positions_;
    double firstRatio_, lastRatio_;
    double deviation_ = 0.0, carry_ = 0.0;
    std::int64_t generated_ = 0;
};

struct OverlapCell {
    std::array<double, 2> sample{};
    double weight = 0.0;
};

bool overlaps(std::span<const float> a, std::span<const float> b) noexcept {
    const std::less<const float *> before;
    return !a.empty() && !b.empty() && before(a.data(), b.data() + b.size()) &&
           before(b.data(), a.data() + a.size());
}

PitchRenderStatus copyNeutral(const PitchRenderBuffers &pcm, PitchRenderCancellation cancellation) {
    constexpr std::size_t chunk = 4096;
    for (std::size_t offset = 0; offset < pcm.sourceLeft.size(); offset += chunk) {
        if (cancellation.requested())
            return PitchRenderStatus::Cancelled;
        const auto bytes = std::min(chunk, pcm.sourceLeft.size() - offset) * sizeof(float);
        std::memcpy(pcm.outputLeft.data() + offset, pcm.sourceLeft.data() + offset, bytes);
        std::memcpy(pcm.outputRight.data() + offset, pcm.sourceRight.data() + offset, bytes);
    }
    return PitchRenderStatus::Complete;
}
} // namespace

bool PitchRenderBuffers::valid() const noexcept {
    const auto count = sourceLeft.size();
    return sourceRight.size() == count && outputLeft.size() == count &&
           outputRight.size() == count && !overlaps(outputLeft, outputRight) &&
           !overlaps(outputLeft, sourceLeft) && !overlaps(outputLeft, sourceRight) &&
           !overlaps(outputRight, sourceLeft) && !overlaps(outputRight, sourceRight);
}

PitchRenderStatus PitchShiftKernel::render(const PitchRenderBuffers &pcm, Trajectory trajectory,
                                           PitchRenderCancellation cancellation) {
    if (!pcm.valid())
        return PitchRenderStatus::InvalidBuffers;
    if (pcm.sourceLeft.size() > static_cast<std::size_t>(kMaxFrames))
        return PitchRenderStatus::InvalidRange;
    if (cancellation.requested())
        return PitchRenderStatus::Cancelled;
    if (pcm.sourceLeft.empty() || trajectory.centsAt == nullptr)
        return copyNeutral(pcm, cancellation);

    const auto length = static_cast<std::int64_t>(pcm.sourceLeft.size());
    TimeMap map(trajectory, length);
    PhaseVocoder vocoder;
    BandlimitedResampler resampler;
    std::vector<OverlapCell> overlap(kRingSize);
    auto cell = [&](std::int64_t position) noexcept -> OverlapCell & {
        return overlap[indexOf(position)];
    };

    auto end = std::llround(map.at(-kHalf)) - kHalf;
    std::int64_t finalized = -BandlimitedResampler::kLeft;
    std::int64_t output = 0;
    for (std::int64_t center = -kHalf; output < length; center += PhaseVocoder::kHop) {
        if (cancellation.requested())
            return PitchRenderStatus::Cancelled;
        const auto start = std::llround(map.at(center)) - kHalf;

        // No later frame can contribute before this frame's start.
        for (; finalized < start; ++finalized) {
            auto &value = cell(finalized);
            value.sample[0] /= value.weight;
            value.sample[1] /= value.weight;
        }
        while (output < length) {
            const double position = map.at(output);
            const auto rightmost =
                static_cast<std::int64_t>(position) + BandlimitedResampler::kRight;
            if (rightmost >= finalized)
                break;
            const auto sample =
                resampler.read(position, [&](auto i) noexcept { return cell(i).sample; });
            pcm.outputLeft[output] = static_cast<float>(sample[0]);
            pcm.outputRight[output] = static_cast<float>(sample[1]);
            ++output;
        }
        if (output == length)
            break;

        const auto inputStart = center - kHalf;
        const auto transient = vocoder.loadFrame(pcm.sourceLeft, pcm.sourceRight, inputStart);
        std::optional<double> displacement;
        if (transient)
            displacement =
                map.at(*transient) - static_cast<double>(start + (*transient - inputStart));
        const int hop = center == -kHalf ? PhaseVocoder::kHop
                                         : static_cast<int>(start + PhaseVocoder::kSize - end);
        vocoder.synthesize(hop, displacement);

        // Recycle cells only as they enter the far end of the active frame.
        // Live WOLA and sinc history together occupy less than 2*N entries.
        for (; end < start + PhaseVocoder::kSize; ++end)
            cell(end) = {};
        for (int i = 0; i < PhaseVocoder::kSize; ++i) {
            auto &value = cell(start + i);
            const auto sample = vocoder.sample(i);
            value.sample[0] += sample[0];
            value.sample[1] += sample[1];
            value.weight += vocoder.weight(i);
        }
    }
    return PitchRenderStatus::Complete;
}

} // namespace dsp::m5
