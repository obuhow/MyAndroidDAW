#include "dsp/OfflineMixdown.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace dsp {

namespace {

struct TrackReader {
    WavReader reader;
    TrackMixParams params;
    std::size_t totalFrames = 0;
    bool exhausted = false;

    TrackReader() = default;
    TrackReader(const TrackReader&) = delete;
    TrackReader& operator=(const TrackReader&) = delete;
    TrackReader(TrackReader&&) = default;
    TrackReader& operator=(TrackReader&&) = default;
};

} // namespace

MixdownResult exportMixToWav(std::span<const MixdownTrackSpec> tracks,
                             const std::string& outputWavPath,
                             WavFormat outputFormat,
                             float masterGain,
                             std::size_t blockSize) {
    MixdownResult result;

    // Validate input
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

    // Open all input files and validate sample rates
    std::vector<std::unique_ptr<TrackReader>> readers;
    readers.reserve(tracks.size());

    std::uint32_t commonSampleRate = 0;

    for (const auto& spec : tracks) {
        auto tr = std::make_unique<TrackReader>();
        tr->params = spec.params;

        if (!tr->reader.open(spec.wavPath)) {
            result.error = "Failed to open input file: " + spec.wavPath;
            return result;
        }

        if (commonSampleRate == 0) {
            commonSampleRate = tr->reader.sampleRate();
        } else if (tr->reader.sampleRate() != commonSampleRate) {
            result.error = "Sample rate mismatch: " + spec.wavPath +
                           " has " + std::to_string(tr->reader.sampleRate()) +
                           " Hz, expected " + std::to_string(commonSampleRate) + " Hz";
            return result;
        }

        tr->totalFrames = tr->reader.totalFrames();
        readers.push_back(std::move(tr));
    }

    // Determine the maximum length (in frames) across all tracks
    std::size_t maxFrames = 0;
    for (const auto& tr : readers) {
        maxFrames = std::max(maxFrames, tr->totalFrames);
    }

    if (maxFrames == 0) {
        result.error = "All input tracks are empty";
        return result;
    }

    // Create output writer (stereo)
    WavWriter writer;
    if (!writer.open(outputWavPath, commonSampleRate, 2, outputFormat)) {
        result.error = "Failed to create output file: " + outputWavPath;
        return result;
    }

    // Create mixer
    Mixer mixer;
    mixer.setMasterGain(masterGain);

    // Prepare track views for mixing
    std::vector<TrackBufferView> trackViews;
    trackViews.resize(readers.size());

    // Temporary buffers for reading track data
    std::vector<std::vector<float>> trackBuffers;
    trackBuffers.resize(readers.size());

    // Output buffer for mixed stereo (2 * blockSize frames)
    std::vector<float> outputBuffer(2 * blockSize);

    float peakLinear = 0.0f;
    std::size_t totalFramesWritten = 0;

    // Process in blocks
    std::size_t framesProcessed = 0;
    while (framesProcessed < maxFrames) {
        const std::size_t framesThisBlock = std::min(blockSize, maxFrames - framesProcessed);

        // Read data for each track
        for (std::size_t i = 0; i < readers.size(); ++i) {
            auto& tr = readers[i];
            auto& view = trackViews[i];
            auto& buffer = trackBuffers[i];

            // Resize buffer to hold interleaved data for this block
            const std::size_t bufferFrames = tr->exhausted ? 0 : framesThisBlock;
            const std::size_t bufferSize = bufferFrames * tr->reader.channels();

            if (bufferSize > buffer.size()) {
                buffer.resize(bufferSize);
            }

            std::size_t framesRead = 0;
            if (!tr->exhausted) {
                framesRead = tr->reader.readFrames(buffer.data(), framesThisBlock);
            }

            if (framesRead < framesThisBlock) {
                // Pad remaining frames with silence
                const std::size_t padFrames = framesThisBlock - framesRead;
                const std::size_t padSamples = padFrames * tr->reader.channels();
                std::fill_n(buffer.data() + framesRead * tr->reader.channels(), padSamples, 0.0f);
                tr->exhausted = true;
            }

            // Set up track view
            view.data = buffer.data();
            view.channels = tr->reader.channels();
            view.numFrames = framesThisBlock;
        }

        // Mix the block
        std::vector<TrackMixParams> mixParams;
        mixParams.reserve(readers.size());
        for (const auto& tr : readers) {
            mixParams.push_back(tr->params);
        }

        mixer.mixBlock(trackViews, mixParams, outputBuffer.data(), framesThisBlock);

        // Update peak level
        for (std::size_t i = 0; i < 2 * framesThisBlock; ++i) {
            const float absVal = std::abs(outputBuffer[i]);
            if (absVal > peakLinear) {
                peakLinear = absVal;
            }
        }

        // Write to output file
        if (!writer.writeFrames(outputBuffer.data(), framesThisBlock)) {
            result.error = "Failed to write to output file";
            writer.close();
            return result;
        }

        totalFramesWritten += framesThisBlock;
        framesProcessed += framesThisBlock;
    }

    // Finalize output file
    if (!writer.close()) {
        result.error = "Failed to finalize output file";
        return result;
    }

    result.ok = true;
    result.framesWritten = totalFramesWritten;
    result.peakLinear = peakLinear;
    return result;
}

} // namespace dsp