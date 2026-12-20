#include "dsp/m5/DelayCompensation.h"

#include <limits>

namespace dsp::m5 {

DelayCompensation::Plan
DelayCompensation::plan(const std::vector<std::vector<std::int64_t>> &serialLatencies,
                        std::size_t preparedCapacity) {
    Plan result;
    if (serialLatencies.size() > kMaxPaths) {
        result.error = "capacity exceeded";
        return result;
    }
    if (serialLatencies.empty()) {
        // allow? all-zero latency path? If no paths, vacuously valid with max 0.
    }
    result.pathCount = serialLatencies.size();
    result.pathLatency.assign(serialLatencies.size(), 0);
    result.compensation.assign(serialLatencies.size(), 0);

    std::int64_t maxLat = 0;
    bool first = true;
    for (std::size_t i = 0; i < serialLatencies.size(); ++i) {
        std::int64_t sum = 0;
        for (std::int64_t v : serialLatencies[i]) {
            if (v < 0) {
                result.error = "negative latency";
                return result;
            }
            // checked add
            if (v > std::numeric_limits<std::int64_t>::max() - sum) {
                result.error = "arithmetic overflow";
                return result;
            }
            sum += v;
        }
        result.pathLatency[i] = sum;
        if (first || sum > maxLat) {
            maxLat = sum;
            first = false;
        }
    }
    if (serialLatencies.empty())
        maxLat = 0;

    for (std::size_t i = 0; i < serialLatencies.size(); ++i) {
        std::int64_t comp = maxLat - result.pathLatency[i];
        if (comp < 0) {
            result.error = "arithmetic overflow";
            return result;
        }
        if (comp > static_cast<std::int64_t>(preparedCapacity)) {
            result.error = "compensation exceeds prepared capacity";
            return result;
        }
        result.compensation[i] = comp;
    }
    result.maxLatency = maxLat;
    // If maxLat exceeds preparedCapacity? compensation for others could be up to maxLat; but
    // compensation is difference, max compensation <= maxLat. If maxLat > capacity, some path with
    // 0 latency would have comp=maxLat > capacity -> caught above. Good.
    result.ok = true;
    return result;
}

bool DelayLine::prepare(std::int64_t delaySamples, std::int32_t maxBlockFrames,
                        M5MetadataAllocator<float> allocator) {
    if (delaySamples < 0)
        return false;
    (void)maxBlockFrames;
    const auto capacity = static_cast<std::size_t>(delaySamples);
    try {
        decltype(bufL_) left(capacity, 0.0F, allocator);
        decltype(bufR_) right(capacity, 0.0F, allocator);
        bufL_ = std::move(left);
        bufR_ = std::move(right);
    } catch (const std::bad_alloc &) {
        return false;
    }
    delay_ = delaySamples;
    capacity_ = capacity;
    pos_ = 0;
    prepared_ = true;
    return true;
}

void DelayLine::reset() noexcept {
    std::fill(bufL_.begin(), bufL_.end(), 0.0f);
    std::fill(bufR_.begin(), bufR_.end(), 0.0f);
    pos_ = 0;
}

void DelayLine::process(const float *inL, const float *inR, float *outL, float *outR,
                        std::int32_t frames) noexcept {
    if (frames <= 0)
        return;
    if (!prepared_) {
        // passthrough
        for (std::int32_t i = 0; i < frames; ++i) {
            outL[i] = inL[i];
            outR[i] = inR[i];
        }
        return;
    }
    if (delay_ == 0) {
        // bit-transparent
        if (outL != inL) {
            for (std::int32_t i = 0; i < frames; ++i)
                outL[i] = inL[i];
        }
        if (outR != inR) {
            for (std::int32_t i = 0; i < frames; ++i)
                outR[i] = inR[i];
        }
        return;
    }
    for (std::int32_t i = 0; i < frames; ++i) {
        // read oldest
        float rL = bufL_[pos_];
        float rR = bufR_[pos_];
        // write new
        bufL_[pos_] = inL[i];
        bufR_[pos_] = inR[i];
        pos_ = (pos_ + 1) % capacity_;
        outL[i] = rL;
        outR[i] = rR;
    }
}

} // namespace dsp::m5
