#include "dsp/PitchTracker.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dsp {

namespace {
constexpr float kTwoPi = 6.28318530717958647692f;
}

PitchTracker::PitchTracker(const Config &cfg) : cfg_(cfg) {
    if (cfg_.frameSize < 2)
        cfg_.frameSize = 2;
    if (cfg_.hopSize < 1)
        cfg_.hopSize = 1;
    if (cfg_.minFreqHz < 1.0f)
        cfg_.minFreqHz = 1.0f;
    if (cfg_.maxFreqHz <= cfg_.minFreqHz)
        cfg_.maxFreqHz = cfg_.minFreqHz * 2.0f;
    if (cfg_.sampleRate < 1)
        cfg_.sampleRate = 48000;
    // clamp frameSize to at most
    pendingBuffer_.assign(static_cast<std::size_t>(cfg_.frameSize), 0.0f);
}

const PitchTracker::Config &PitchTracker::config() const noexcept { return cfg_; }

void PitchTracker::reset() noexcept {
    pendingCount_ = 0;
    totalProcessedFrames_ = 0;
    lastResults_.clear();
    std::fill(pendingBuffer_.begin(), pendingBuffer_.end(), 0.0f);
}

float PitchTracker::freqToMidiFloat(float freqHz) noexcept {
    if (freqHz <= 0.0f || !std::isfinite(freqHz))
        return 0.0f;
    return 69.0f + 12.0f * std::log2(freqHz / 440.0f);
}

void PitchTracker::freqToMidiAndCents(float freqHz, std::int32_t &outMidiNote,
                                      float &outCents) noexcept {
    if (freqHz <= 0.0f || !std::isfinite(freqHz)) {
        outMidiNote = -1;
        outCents = 0.0f;
        return;
    }
    const float midi = freqToMidiFloat(freqHz);
    int32_t note = static_cast<std::int32_t>(std::lround(static_cast<double>(midi)));
    if (note < 0)
        note = 0;
    if (note > 127)
        note = 127;
    outMidiNote = note;
    float cents = (midi - static_cast<float>(note)) * 100.0f;
    if (cents > 50.0f)
        cents = 50.0f;
    if (cents < -50.0f)
        cents = -50.0f;
    outCents = cents;
}

float PitchTracker::midiToFreqHz(std::int32_t midiNote) noexcept {
    if (midiNote < 0 || midiNote > 127)
        return 0.0f;
    return 440.0f * std::pow(2.0f, (static_cast<float>(midiNote) - 69.0f) / 12.0f);
}

// Analyze a single frame, returns freqHz (0 if unvoiced) and sets confidence.
float PitchTracker::analyzeFrame(const float *frame, float &outConfidence) const noexcept {
    outConfidence = 0.0f;
    if (frame == nullptr)
        return 0.0f;
    const int32_t frameSize = cfg_.frameSize;
    const int32_t sr = cfg_.sampleRate;

    // RMS
    double sumSq = 0.0;
    for (int32_t i = 0; i < frameSize; ++i) {
        const float x = frame[i];
        sumSq += static_cast<double>(x) * x;
    }
    const float rms = static_cast<float>(std::sqrt(sumSq / static_cast<double>(frameSize)));
    if (rms < cfg_.silenceRmsThreshold) {
        return 0.0f;
    }

    const int32_t minLag =
        std::max(1, static_cast<int32_t>(std::floor(static_cast<float>(sr) / cfg_.maxFreqHz)));
    const int32_t maxLag = std::min(
        frameSize / 2, static_cast<int32_t>(std::ceil(static_cast<float>(sr) / cfg_.minFreqHz)));
    if (maxLag <= minLag)
        return 0.0f;

    float freq = 0.0f;
    float conf = 0.0f;

    if (cfg_.algo == Algorithm::MPM) {
        // NSDF
        std::vector<float> nsdf(static_cast<std::size_t>(maxLag + 1), 0.0f);
        // compute for tau in [0..maxLag]
        for (int32_t tau = 0; tau <= maxLag; ++tau) {
            double acf = 0.0;
            double energy = 0.0;
            for (int32_t i = 0; i + tau < frameSize; ++i) {
                acf += static_cast<double>(frame[i]) * frame[i + tau];
                energy += static_cast<double>(frame[i]) * frame[i] +
                          static_cast<double>(frame[i + tau]) * frame[i + tau];
            }
            if (energy > 0.0) {
                nsdf[static_cast<std::size_t>(tau)] = static_cast<float>(2.0 * acf / energy);
            } else {
                nsdf[static_cast<std::size_t>(tau)] = 0.0f;
            }
        }
        // find global max in [minLag, maxLag]
        float globalMax = 0.0f;
        for (int32_t tau = minLag; tau <= maxLag; ++tau) {
            if (nsdf[static_cast<std::size_t>(tau)] > globalMax)
                globalMax = nsdf[static_cast<std::size_t>(tau)];
        }
        if (globalMax <= 0.0f) {
            outConfidence = 0.0f;
            return 0.0f;
        }
        // Clarity gate: a real periodic signal has a peak that stands out from the
        // background autocorrelation; white noise has a flat NSDF (~0.75 everywhere).
        double meanNsdf = 0.0;
        int cntNsdf = 0;
        for (int32_t tau = minLag; tau <= maxLag; ++tau) {
            meanNsdf += nsdf[static_cast<std::size_t>(tau)];
            ++cntNsdf;
        }
        if (cntNsdf > 0)
            meanNsdf /= cntNsdf;
        if (globalMax - static_cast<float>(meanNsdf) < 0.25f) {
            outConfidence = globalMax;
            return 0.0f;
        }
        const float threshold = 0.93f * globalMax;
        // find first key positive maximum after first zero crossing
        // McLeod: find first peak >= threshold after the signal crosses zero
        // McLeod: find first peak >= threshold after the signal crosses zero
        int32_t bestTau = -1;
        for (int32_t tau = minLag; tau < maxLag; ++tau) {
            float prev = nsdf[static_cast<std::size_t>(tau)];
            float cur = nsdf[static_cast<std::size_t>(tau + 1)];
            if (prev >= threshold && cur < prev) {
                // peak at tau
                if (prev >= threshold) {
                    bestTau = tau;
                    break;
                }
            }
        }
        if (bestTau < 0) {
            // fallback: tau of global max
            for (int32_t tau = minLag; tau <= maxLag; ++tau) {
                if (nsdf[static_cast<std::size_t>(tau)] == globalMax) {
                    bestTau = tau;
                    break;
                }
            }
        }
        if (bestTau < 0)
            bestTau = minLag;
        // parabolic interpolation
        float tauFloat = static_cast<float>(bestTau);
        if (bestTau > minLag && bestTau < maxLag) {
            float alpha = nsdf[static_cast<std::size_t>(bestTau - 1)];
            float beta = nsdf[static_cast<std::size_t>(bestTau)];
            float gamma = nsdf[static_cast<std::size_t>(bestTau + 1)];
            float denom = alpha - 2.0f * beta + gamma;
            if (std::fabs(denom) > 1e-12f) {
                tauFloat = static_cast<float>(bestTau) + (alpha - gamma) / (2.0f * denom);
            }
        }
        if (tauFloat < 1.0f)
            tauFloat = 1.0f;
        freq = static_cast<float>(sr) / tauFloat;
        conf = globalMax;
        if (conf < 0.0f)
            conf = 0.0f;
        if (conf > 1.0f)
            conf = 1.0f;
    } else {
        // YIN
        // difference function d(tau)
        std::vector<float> d(static_cast<std::size_t>(maxLag + 1), 0.0f);
        for (int32_t tau = 1; tau <= maxLag; ++tau) {
            double acc = 0.0;
            for (int32_t i = 0; i + tau < frameSize; ++i) {
                const float diff = frame[i] - frame[i + tau];
                acc += static_cast<double>(diff) * diff;
            }
            d[static_cast<std::size_t>(tau)] = static_cast<float>(acc);
        }
        // CMNDF
        std::vector<float> cmndf(static_cast<std::size_t>(maxLag + 1), 1.0f);
        double runningSum = 0.0;
        for (int32_t tau = 1; tau <= maxLag; ++tau) {
            runningSum += d[static_cast<std::size_t>(tau)];
            if (runningSum > 0.0) {
                cmndf[static_cast<std::size_t>(tau)] =
                    static_cast<float>(d[static_cast<std::size_t>(tau)] * tau / runningSum);
            } else {
                cmndf[static_cast<std::size_t>(tau)] = 1.0f;
            }
        }
        // find first local min below threshold
        const float yinThreshold = 1.0f - cfg_.confidenceThreshold;
        int32_t bestTau = -1;
        // search from minLag
        for (int32_t tau = minLag; tau < maxLag; ++tau) {
            float cur = cmndf[static_cast<std::size_t>(tau)];
            float next = cmndf[static_cast<std::size_t>(tau + 1)];
            if (cur < yinThreshold && cur < next) {
                // local min at tau
                bestTau = tau;
                break;
            }
        }
        if (bestTau < 0) {
            // global min in range
            float bestVal = 1e9f;
            for (int32_t tau = minLag; tau <= maxLag; ++tau) {
                if (cmndf[static_cast<std::size_t>(tau)] < bestVal) {
                    bestVal = cmndf[static_cast<std::size_t>(tau)];
                    bestTau = tau;
                }
            }
        }
        if (bestTau < 0)
            bestTau = minLag;
        // parabolic interpolation
        float tauFloat = static_cast<float>(bestTau);
        if (bestTau > minLag && bestTau < maxLag) {
            float s0 = cmndf[static_cast<std::size_t>(bestTau - 1)];
            float s1 = cmndf[static_cast<std::size_t>(bestTau)];
            float s2 = cmndf[static_cast<std::size_t>(bestTau + 1)];
            float denom = s0 - 2.0f * s1 + s2;
            if (std::fabs(denom) > 1e-12f) {
                tauFloat = static_cast<float>(bestTau) + (s0 - s2) / (2.0f * denom);
            }
        }
        if (tauFloat < 1.0f)
            tauFloat = 1.0f;
        freq = static_cast<float>(sr) / tauFloat;
        conf = 1.0f - cmndf[static_cast<std::size_t>(bestTau)];
        if (conf < 0.0f)
            conf = 0.0f;
        if (conf > 1.0f)
            conf = 1.0f;
    }

    // Filter
    if (freq < cfg_.minFreqHz || freq > cfg_.maxFreqHz) {
        outConfidence = conf;
        // still possibly unvoiced due to freq range
        // but confidence reported? spec: voiced false
        return 0.0f; // will set voiced false in processOffline
    }
    if (conf < cfg_.confidenceThreshold) {
        outConfidence = conf;
        return 0.0f;
    }
    outConfidence = conf;
    return freq;
}

std::vector<PitchTracker::Result> PitchTracker::processOffline(const float *inputMono,
                                                               std::int64_t numFrames) {
    lastResults_.clear();
    if (inputMono == nullptr || numFrames <= 0) {
        return lastResults_;
    }
    const int32_t frameSize = cfg_.frameSize;
    const int32_t hopSize = cfg_.hopSize;
    const int32_t total = static_cast<int32_t>(numFrames);
    // number of frames
    int32_t count = 0;
    if (total >= frameSize) {
        count = (total - frameSize) / hopSize + 1;
    }
    if (count <= 0)
        count = 0;

    std::vector<Result> raw(static_cast<std::size_t>(count));
    // process each frame
    int64_t frameIndexUnused = 0;
    (void)frameIndexUnused;
    for (int32_t i = 0; i < count; ++i) {
        const float *ptr = inputMono + static_cast<std::size_t>(i) * hopSize;
        float conf = 0.0f;
        float f = analyzeFrame(ptr, conf);
        // build result
        Result r{};
        r.frameIndex = static_cast<std::int64_t>(i) * hopSize;
        if (f > 0.0f) {
            r.voiced = true;
            r.freqHz = f;
            r.confidence = conf;
            freqToMidiAndCents(f, r.midiNote, r.centsDeviation);
        } else {
            r.voiced = false;
            r.freqHz = 0.0f;
            r.midiNote = -1;
            r.centsDeviation = 0.0f;
            r.confidence = conf;
        }
        raw[static_cast<std::size_t>(i)] = r;
    }

    // median smooth 3
    if (cfg_.medianSmooth3 && count >= 3) {
        std::vector<Result> smoothed = raw;
        for (int32_t i = 1; i < count - 1; ++i) {
            // if single voiced between two unvoiced -> unvoiced
            bool leftVoiced = raw[static_cast<std::size_t>(i - 1)].voiced;
            bool curVoiced = raw[static_cast<std::size_t>(i)].voiced;
            bool rightVoiced = raw[static_cast<std::size_t>(i + 1)].voiced;
            if (curVoiced && !leftVoiced && !rightVoiced) {
                smoothed[static_cast<std::size_t>(i)].voiced = false;
                smoothed[static_cast<std::size_t>(i)].freqHz = 0.0f;
                smoothed[static_cast<std::size_t>(i)].midiNote = -1;
                smoothed[static_cast<std::size_t>(i)].centsDeviation = 0.0f;
                continue;
            }
            if (curVoiced && leftVoiced && rightVoiced) {
                // median of three freqs
                float a = raw[static_cast<std::size_t>(i - 1)].freqHz;
                float b = raw[static_cast<std::size_t>(i)].freqHz;
                float c = raw[static_cast<std::size_t>(i + 1)].freqHz;
                float med = b;
                // median
                if ((a <= b && b <= c) || (c <= b && b <= a))
                    med = b;
                else if ((b <= a && a <= c) || (c <= a && a <= b))
                    med = a;
                else
                    med = c;
                smoothed[static_cast<std::size_t>(i)].freqHz = med;
                float conf = raw[static_cast<std::size_t>(i)].confidence;
                smoothed[static_cast<std::size_t>(i)].confidence = conf;
                freqToMidiAndCents(med, smoothed[static_cast<std::size_t>(i)].midiNote,
                                   smoothed[static_cast<std::size_t>(i)].centsDeviation);
            }
        }
        // endpoints: apply single-voiced suppression? For i=0 and last, leave as is (or suppress if
        // isolated?) spec says window of 3; endpoints no full window. Keep raw.
        raw = smoothed;
    }

    lastResults_ = raw;
    return lastResults_;
}

bool PitchTracker::processBlock(const float *inputMono, std::int32_t frames,
                                Result &outResult) noexcept {
    if (inputMono == nullptr || frames <= 0) {
        // produce nothing? return false
        return false;
    }
    // accumulate into pending buffer; when frameSize reached, analyze
    // We'll implement simple: maintain pendingBuffer_ as ring; append frames; when enough, analyze
    // one hop. For simplicity and RT-safety (no alloc): pendingBuffer_ fixed size
    // frameSize+hopSize? We'll use a simple shift buffer of size frameSize. Strategy: append to
    // pending; if pendingCount_ + frames >= frameSize, analyze. But processBlock may be called with
    // arbitrary frames. We'll buffer. Use pendingBuffer_ as capacity frameSize + hopSize? Let's
    // allocate frameSize+hopSize in constructor? Currently frameSize. We'll just handle: copy input
    // into a temp? no alloc. Use pendingBuffer_ size frameSize. Append up to frames, when reach
    // frameSize analyze and shift by hopSize. Simpler: if frames >= frameSize, analyze first
    // frameSize directly, return true.
    if (frames >= cfg_.frameSize) {
        float conf = 0.0f;
        float f = analyzeFrame(inputMono, conf);
        Result r{};
        r.frameIndex = totalProcessedFrames_;
        if (f > 0.0f) {
            r.voiced = true;
            r.freqHz = f;
            r.confidence = conf;
            freqToMidiAndCents(f, r.midiNote, r.centsDeviation);
        } else {
            r.voiced = false;
            r.freqHz = 0.0f;
            r.midiNote = -1;
            r.centsDeviation = 0.0f;
            r.confidence = conf;
        }
        outResult = r;
        totalProcessedFrames_ += cfg_.hopSize;
        lastResults_.clear();
        lastResults_.push_back(r);
        return true;
    }
    // buffering path (may allocate? pendingBuffer_ fixed). We'll append into pendingBuffer_.
    // Ensure capacity
    if (pendingBuffer_.size() < static_cast<std::size_t>(cfg_.frameSize)) {
        pendingBuffer_.assign(static_cast<std::size_t>(cfg_.frameSize), 0.0f);
    }
    // If pendingCount_ + frames <= frameSize, append
    std::size_t idx = pendingCount_;
    std::size_t toCopy = static_cast<std::size_t>(frames);
    if (idx + toCopy > pendingBuffer_.size())
        toCopy = pendingBuffer_.size() - idx;
    for (std::size_t i = 0; i < toCopy; ++i) {
        pendingBuffer_[idx + i] = inputMono[i];
    }
    pendingCount_ += toCopy;
    if (pendingCount_ >= static_cast<std::size_t>(cfg_.frameSize)) {
        float conf = 0.0f;
        float f = analyzeFrame(pendingBuffer_.data(), conf);
        Result r{};
        r.frameIndex = totalProcessedFrames_;
        if (f > 0.0f) {
            r.voiced = true;
            r.freqHz = f;
            r.confidence = conf;
            freqToMidiAndCents(f, r.midiNote, r.centsDeviation);
        } else {
            r.voiced = false;
            r.freqHz = 0.0f;
            r.midiNote = -1;
            r.centsDeviation = 0.0f;
            r.confidence = conf;
        }
        outResult = r;
        // shift by hopSize
        if (cfg_.hopSize < static_cast<int32_t>(pendingBuffer_.size())) {
            std::move(pendingBuffer_.begin() + cfg_.hopSize, pendingBuffer_.end(),
                      pendingBuffer_.begin());
        }
        pendingCount_ = pendingCount_ > static_cast<std::size_t>(cfg_.hopSize)
                            ? pendingCount_ - static_cast<std::size_t>(cfg_.hopSize)
                            : 0;
        totalProcessedFrames_ += cfg_.hopSize;
        lastResults_.clear();
        lastResults_.push_back(r);
        return true;
    }
    return false;
}

const std::vector<PitchTracker::Result> &PitchTracker::getLastResults() const noexcept {
    return lastResults_;
}

} // namespace dsp
