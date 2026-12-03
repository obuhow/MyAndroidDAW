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
    std::size_t startFrame = 0;
    std::size_t totalFrames = 0;
    bool exhausted = false;
};

} // namespace

MixdownResult exportMixToWav(std::span<const MixdownTrackSpec> tracks,
                             const std::string &outputWavPath, WavFormat outputFormat,
                             float masterGain, std::size_t blockSize) {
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

        tr->totalFrames = tr->reader.totalFrames();
        readers.push_back(std::move(tr));
    }

    std::size_t maxFrames = 0;
    for (const auto &tr : readers) {
        if (tr->totalFrames > std::numeric_limits<std::size_t>::max() - tr->startFrame) {
            result.error = "Track start frame is out of range";
            return result;
        }
        maxFrames = std::max(maxFrames, tr->startFrame + tr->totalFrames);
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

    std::vector<TrackBufferView> trackViews;
    trackViews.resize(readers.size());

    std::vector<std::vector<float>> trackBuffers;
    trackBuffers.resize(readers.size());

    std::vector<float> outputBuffer(2 * blockSize);

    float peakLinear = 0.0f;
    std::size_t totalFramesWritten = 0;

    std::size_t framesProcessed = 0;
    while (framesProcessed < maxFrames) {
        const std::size_t framesThisBlock = std::min(blockSize, maxFrames - framesProcessed);

        for (std::size_t i = 0; i < readers.size(); ++i) {
            auto &tr = readers[i];
            auto &view = trackViews[i];
            auto &buffer = trackBuffers[i];

            const std::size_t channels = tr->reader.channels();
            const std::size_t bufferSize = framesThisBlock * channels;
            if (bufferSize > buffer.size()) {
                buffer.resize(bufferSize);
            }
            // Silence before the track start frame and after its end.
            std::fill_n(buffer.data(), bufferSize, 0.0f);

            const std::size_t blockEnd = framesProcessed + framesThisBlock;
            if (!tr->exhausted && blockEnd > tr->startFrame) {
                const std::size_t destFrame =
                    framesProcessed >= tr->startFrame ? 0 : tr->startFrame - framesProcessed;
                const std::size_t framesWanted = framesThisBlock - destFrame;
                if (framesWanted > 0) {
                    const std::size_t framesRead =
                        tr->reader.readFrames(buffer.data() + destFrame * channels, framesWanted);
                    if (framesRead < framesWanted) {
                        tr->exhausted = true;
                    }
                }
            }

            view.data = buffer.data();
            view.channels = tr->reader.channels();
            view.numFrames = framesThisBlock;
        }

        std::vector<TrackMixParams> mixParams;
        mixParams.reserve(readers.size());
        for (const auto &tr : readers) {
            mixParams.push_back(tr->params);
        }

        mixer.mixBlock(trackViews, mixParams, outputBuffer.data(), framesThisBlock);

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