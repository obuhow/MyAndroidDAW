#include "dsp/OfflineMixdown.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace dsp {

namespace {

struct TrackReader {
    WavReader reader;
    TrackMixParams params;
    // Per-track channel EQ (Spec 007). Owned here so its filter state persists
    // across blocks. Allocated before the block loop, never inside it.
    ChannelEq eq;
    bool eqActive = false;
    std::size_t startFrame = 0;
    // Frames of the trimmed region that are still to be read.
    std::size_t remainingFrames = 0;
    bool exhausted = false;
};

} // namespace

MixdownResult exportMixToWav(std::span<const MixdownTrackSpec> tracks,
                             const std::string &outputWavPath, WavFormat outputFormat,
                             float masterGain, std::size_t blockSize,
                             const MasterLimiterParams &masterLimiter) {
    MixdownResult result;

    if (tracks.empty()) {
        result.error = "No tracks provided for mixdown";
        return result;
    }

    if (blockSize == 0) {
        result.error = "Block size must be greater than zero";
        return result;
    }

    if (masterGain < 0.0f || !std::isfinite(masterGain)) {
        result.error = "Invalid master gain";
        return result;
    }

    std::vector<std::unique_ptr<TrackReader>> readers;
    readers.reserve(tracks.size());

    std::uint32_t commonSampleRate = 0;

    for (const auto &spec : tracks) {
        auto tr = std::make_unique<TrackReader>();
        tr->params = spec.params;
        tr->startFrame = spec.startFrame;

        if (!tr->reader.open(spec.wavPath)) {
            result.error = "Failed to open input file: " + spec.wavPath;
            return result;
        }

        if (commonSampleRate == 0) {
            commonSampleRate = tr->reader.sampleRate();
        } else if (tr->reader.sampleRate() != commonSampleRate) {
            result.error = "Sample rate mismatch: " + spec.wavPath + " has " +
                           std::to_string(tr->reader.sampleRate()) + " Hz, expected " +
                           std::to_string(commonSampleRate) + " Hz";
            return result;
        }

        // Spec 007: prepare the per-track channel EQ once, before the block
        // loop. The filter state then persists across blocks and the block
        // loop performs no allocation.
        tr->eqActive = spec.eq.enabled;
        if (tr->eqActive) {
            tr->eq.prepare(tr->reader.sampleRate());
            tr->eq.setParams(spec.eq);
        }

        // Non-destructive trim: skip the frames before the clip and stop after the
        // requested length. The source file itself is never modified.
        const std::size_t fileFrames = tr->reader.totalFrames();
        const std::size_t trim = std::min(spec.trimStartFrames, fileFrames);
        if (trim > 0 && !tr->reader.seekFrame(trim)) {
            result.error = "Failed to seek to trim offset in file: " + spec.wavPath;
            return result;
        }
        const std::size_t available = fileFrames - trim;
        tr->remainingFrames =
            spec.lengthFrames > 0 ? std::min(spec.lengthFrames, available) : available;

        readers.push_back(std::move(tr));
    }

    std::size_t maxFrames = 0;
    for (const auto &tr : readers) {
        if (tr->remainingFrames > std::numeric_limits<std::size_t>::max() - tr->startFrame) {
            result.error = "Track start frame is out of range";
            return result;
        }
        maxFrames = std::max(maxFrames, tr->startFrame + tr->remainingFrames);
    }

    if (maxFrames == 0) {
        result.error = "All input tracks are empty";
        return result;
    }

    WavWriter writer;
    if (!writer.open(outputWavPath, commonSampleRate, 2, outputFormat)) {
        result.error = "Failed to create output file: " + outputWavPath;
        return result;
    }

    Mixer mixer;
    mixer.setMasterGain(masterGain);

    // Spec 007: the master limiter runs after the mixer, before the peak is
    // measured and the block is written out. Prepared once before the loop.
    MasterLimiter limiter;
    const bool limiterActive = masterLimiter.enabled;
    if (limiterActive) {
        limiter.prepare(commonSampleRate);
        limiter.setParams(masterLimiter);
    }

    std::vector<TrackBufferView> trackViews;
    trackViews.resize(readers.size());

    std::vector<std::vector<float>> trackBuffers;
    trackBuffers.resize(readers.size());

    std::vector<TrackMixParams> mixParams;
    mixParams.reserve(readers.size());

    std::vector<float> outputBuffer(2 * blockSize);

    float peakLinear = 0.0f;
    std::size_t totalFramesWritten = 0;

    std::size_t framesProcessed = 0;
    while (framesProcessed < maxFrames) {
        const std::size_t framesThisBlock = std::min(blockSize, maxFrames - framesProcessed);

        mixParams.clear();
        mixParams.reserve(readers.size());

        for (std::size_t i = 0; i < readers.size(); ++i) {
            auto &tr = readers[i];
            auto &view = trackViews[i];
            auto &buffer = trackBuffers[i];

            const std::size_t channels = tr->reader.channels();
            const std::size_t bufferSize = framesThisBlock * channels;
            if (bufferSize > buffer.size()) {
                buffer.resize(bufferSize);
            }
            // Silence before the track start frame, after its end and behind the trim.
            std::fill_n(buffer.data(), bufferSize, 0.0f);

            const std::size_t blockEnd = framesProcessed + framesThisBlock;
            if (!tr->exhausted && blockEnd > tr->startFrame) {
                const std::size_t destFrame =
                    framesProcessed >= tr->startFrame ? 0 : tr->startFrame - framesProcessed;
                const std::size_t framesWanted =
                    std::min(framesThisBlock - destFrame, tr->remainingFrames);
                if (framesWanted > 0) {
                    const std::size_t framesRead =
                        tr->reader.readFrames(buffer.data() + destFrame * channels, framesWanted);
                    tr->remainingFrames -= framesRead;
                    if (framesRead < framesWanted) {
                        tr->exhausted = true;
                    }
                }
            }

            // Spec 007: the channel EQ runs per track before the mixer, so the
            // mono path never touches the panorama and the stereo path keeps
            // its image. Mono buffers use the dedicated mono path.
            if (tr->eqActive) {
                if (tr->reader.channels() == 1) {
                    tr->eq.processMonoInPlace(buffer.data(), framesThisBlock);
                } else if (tr->reader.channels() == 2) {
                    tr->eq.processStereoInPlace(buffer.data(), framesThisBlock);
                }
            }

            view.data = buffer.data();
            view.channels = tr->reader.channels();
            view.numFrames = framesThisBlock;

            mixParams.push_back(tr->params);
        }

        mixer.mixBlock(trackViews, mixParams, outputBuffer.data(), framesThisBlock);

        if (limiterActive) {
            limiter.processStereoInPlace(outputBuffer.data(), framesThisBlock);
        }

        for (std::size_t i = 0; i < 2 * framesThisBlock; ++i) {
            const float absVal = std::abs(outputBuffer[i]);
            if (absVal > peakLinear) {
                peakLinear = absVal;
            }
        }

        if (!writer.writeFrames(outputBuffer.data(), framesThisBlock)) {
            result.error = "Failed to write to output file";
            writer.close();
            return result;
        }

        totalFramesWritten += framesThisBlock;
        framesProcessed += framesThisBlock;
    }

    if (!writer.close()) {
        result.error = "Failed to finalize output file";
        return result;
    }

    result.ok = true;
    result.framesWritten = totalFramesWritten;
    result.sampleRate = commonSampleRate;
    result.peakLinear = peakLinear;
    return result;
}

} // namespace dsp
