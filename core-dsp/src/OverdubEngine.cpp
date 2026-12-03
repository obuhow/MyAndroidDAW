#include "dsp/OverdubEngine.h"

#include <algorithm>
#include <cmath>

namespace dsp {

OverdubEngine::OverdubEngine(const OverdubConfig &cfg) : cfg_(cfg) {
    if (cfg_.sampleRate <= 0) {
        cfg_.sampleRate = 48000;
    }
    if (cfg_.framesPerBlock <= 0) {
        cfg_.framesPerBlock = 256;
    }
    latencyState_.sampleRate = cfg_.sampleRate;
}

void OverdubEngine::processCapture(const float * /*inputInterleaved*/, std::int32_t /*frames*/,
                                   std::int64_t /*captureFramePosition*/) {
    // Real-time capture handling is owned by the AudioEngine / Oboe layer. This
    // core-dsp entry point is kept for API parity with M4 and performs no work
    // beyond the documented bounded, allocation-free contract.
}

void OverdubEngine::processPlayback(float * /*outputInterleaved*/, std::int32_t /*frames*/,
                                    const float *const * /*playbackTrackBuffers*/,
                                    std::int32_t /*numTracks*/, std::int64_t & /*metronomePhase*/,
                                    std::int64_t /*engineFramePosition*/) {
    // Real-time playback mixing is owned by the AudioEngine / Oboe layer.
}

void OverdubEngine::updateLatencyState(const LatencyState &state) {
    LatencyState copy = state;
    if (copy.sampleRate <= 0) {
        copy.sampleRate = cfg_.sampleRate;
    }
    std::lock_guard<std::mutex> lock(latencyMutex_);
    latencyState_ = copy;
}

void OverdubEngine::setMetronomeEnabled(bool enabled) noexcept {
    metronomeEnabled_.store(enabled, std::memory_order_relaxed);
}

void OverdubEngine::setMetronomeGainDb(float gainDb) noexcept { metronomeGainDb_ = gainDb; }

void OverdubEngine::setClickSound(const float *samples, std::int32_t numFrames) {
    if (samples == nullptr || numFrames <= 0) {
        clickSamples_.clear();
        return;
    }
    clickSamples_.assign(samples, samples + numFrames);
}

std::int64_t OverdubEngine::computeClipStartFrame(std::int64_t engineFrameAtRecordStart) const {
    LatencyState state;
    {
        std::lock_guard<std::mutex> lock(latencyMutex_);
        state = latencyState_;
    }
    if (state.sampleRate <= 0) {
        state.sampleRate = cfg_.sampleRate;
    }
    return engineFrameAtRecordStart - state.totalOffsetFrames();
}

LatencyState OverdubEngine::latencyState() const {
    std::lock_guard<std::mutex> lock(latencyMutex_);
    return latencyState_;
}

bool OverdubEngine::metronomeEnabled() const noexcept {
    return metronomeEnabled_.load(std::memory_order_relaxed);
}

const OverdubConfig &OverdubEngine::config() const noexcept { return cfg_; }

} // namespace dsp
