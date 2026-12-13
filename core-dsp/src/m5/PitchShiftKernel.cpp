#include "dsp/m5/PitchShiftKernel.h"

#include "M5PreparationMemoryScope.h"

#include "dsp/m5/BandlimitedResampler.h"
#include "dsp/m5/M5RenderSession.h"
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
        : trajectory_(trajectory), length_(length),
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
    std::array<double, kRingSize> positions_{};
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

struct M5RenderSession::SpectralState {
    explicit SpectralState(PitchShiftKernel::Trajectory trajectory, std::int64_t frames)
        : map(trajectory, frames), end(std::llround(map.at(-kHalf)) - kHalf) {}

    OverlapCell &cell(std::int64_t position) noexcept { return overlap[indexOf(position)]; }

    bool synthesize(RenderStereoSource source, std::int64_t length, std::int64_t start) {
        // This window starts entirely before source sample zero. Every subsequent
        // frame brings in just one hop. Keep padding and transient coordinates
        // identical to the whole-render loadFrame call.
        constexpr auto retained = PhaseVocoder::kSize - PhaseVocoder::kHop;
        if (center == -kHalf) {
            left.fill(0.0f);
            right.fill(0.0f);
        } else {
            std::memmove(left.data(), left.data() + PhaseVocoder::kHop, retained * sizeof(float));
            std::memmove(right.data(), right.data() + PhaseVocoder::kHop, retained * sizeof(float));
            const auto first = center + kHalf - PhaseVocoder::kHop;
            const auto count = std::clamp<std::int64_t>(length - first, 0, PhaseVocoder::kHop);
            auto nextLeft = std::span(left).subspan(retained);
            auto nextRight = std::span(right).subspan(retained);
            if (count &&
                !source.read(source.context, first, nextLeft.first(count), nextRight.first(count)))
                return false;
            std::fill(nextLeft.begin() + count, nextLeft.end(), 0.0f);
            std::fill(nextRight.begin() + count, nextRight.end(), 0.0f);
        }
        const auto transient = vocoder.loadFrameWindow(left, right);
        std::optional<double> displacement;
        if (transient) {
            const auto absoluteTransient = center - kHalf + *transient;
            displacement = map.at(absoluteTransient) - static_cast<double>(start + *transient);
        }
        const int hop = center == -kHalf ? PhaseVocoder::kHop
                                         : static_cast<int>(start + PhaseVocoder::kSize - end);
        vocoder.synthesize(hop, displacement);
        for (; end < start + PhaseVocoder::kSize; ++end)
            cell(end) = {};
        for (int i = 0; i < PhaseVocoder::kSize; ++i) {
            auto &value = cell(start + i);
            const auto sample = vocoder.sample(i);
            value.sample[0] += sample[0];
            value.sample[1] += sample[1];
            value.weight += vocoder.weight(i);
        }
        center += PhaseVocoder::kHop;
        return true;
    }

    TimeMap map;
    PhaseVocoder vocoder;
    BandlimitedResampler resampler;
    std::array<OverlapCell, kRingSize> overlap{};
    std::array<float, PhaseVocoder::kSize> left{}, right{};
    std::int64_t end;
    std::int64_t center = -kHalf;
    std::int64_t finalized = -BandlimitedResampler::kLeft;
};

M5RenderSession::M5RenderSession(std::int64_t frames, RenderStereoSource source,
                                 PitchShiftKernel::Trajectory trajectory)
    : source_(source), length_(frames) {
    if (frames < 0 || frames > PitchShiftKernel::kMaxFrames || (frames && !source.read)) {
        failure_ = Status::InvalidRange;
    } else if (frames && trajectory.centsAt) {
        M5_PREPARATION_MEMORY(SpectralScratch);
        spectral_ = std::make_unique<SpectralState>(trajectory, frames);
    }
}

M5RenderSession::~M5RenderSession() = default;

M5RenderSession::Status M5RenderSession::read(std::span<float> left, std::span<float> right,
                                              PitchRenderCancellation cancellation) {
    if (failure_ != Status::Complete)
        return failure_;
    if (left.size() != right.size() || left.size() > kMaxPartition || overlaps(left, right) ||
        static_cast<std::int64_t>(left.size()) > length_ - output_)
        return Status::InvalidRange;
    if (cancellation.requested())
        return failure_ = Status::Cancelled;
    if (left.empty())
        return Status::Complete;
    if (!spectral_) {
        if (!source_.read(source_.context, output_, left, right))
            return failure_ = Status::SourceFailed;
        output_ += static_cast<std::int64_t>(left.size());
        return Status::Complete;
    }

    auto &s = *spectral_;
    std::size_t written = 0;
    while (written < left.size()) {
        if (cancellation.requested())
            return failure_ = Status::Cancelled;
        const auto start = std::llround(s.map.at(s.center)) - kHalf;
        for (; s.finalized < start; ++s.finalized) {
            auto &value = s.cell(s.finalized);
            value.sample[0] /= value.weight;
            value.sample[1] /= value.weight;
        }
        while (written < left.size()) {
            const auto position = s.map.at(output_);
            const auto rightmost =
                static_cast<std::int64_t>(position) + BandlimitedResampler::kRight;
            if (rightmost >= s.finalized)
                break;
            const auto sample =
                s.resampler.read(position, [&](auto i) { return s.cell(i).sample; });
            left[written] = static_cast<float>(sample[0]);
            right[written] = static_cast<float>(sample[1]);
            ++written;
            ++output_;
        }
        if (written < left.size() && !s.synthesize(source_, length_, start))
            return failure_ = Status::SourceFailed;
    }
    return Status::Complete;
}

} // namespace dsp::m5
