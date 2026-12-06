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

// Spec 009: the send bus applies the same equal-power pan law as the dry mix
// (see Mixer.cpp computePanGains), minus the master gain: the send is tapped
// post-fader, before the master stage. The wet return is multiplied by the
// master gain after the reverb.

struct TrackReader {
    WavReader reader;
    TrackMixParams params;
    // Per-track channel EQ (Spec 007). Owned here so its filter state persists
    // across blocks. Allocated before the block loop, never inside it.
    ChannelEq eq;
    ChannelEqParams eqParams{};
    bool eqActive = false;
    std::size_t startFrame = 0;
    // Frames of the trimmed region that are still to be read.
    std::size_t remainingFrames = 0;
    // File offset the reader is parked at (trim, Spec 006); a custom export range
    // (Spec 013.1) seeks further from here when it cuts into a crossing clip.
    std::size_t trimOffset = 0;
    bool exhausted = false;
    // Post-fader reverb send (Spec 009), clamped to 0..1.
    float reverbSend = 0.0f;
    TrackRole role = TrackRole::Other;
    DynamicBandConfig dynamicEqBands[DynamicBiquadEQ::kMaxBands]{};
    std::size_t dynamicEqBandCount = 0;
    UnmaskingMode unmaskMode = UnmaskingMode::Off;
    StaticCarveBand staticCarveBands[SidechainUnmasker::kMaxBands]{};
    std::size_t staticCarveBandCount = 0;
    SidechainBandConfig unmaskBands[SidechainUnmasker::kMaxBands]{};
    std::size_t unmaskBandCount = 0;
};

} // namespace

MixdownResult exportMixToWav(std::span<const MixdownTrackSpec> tracks,
                             const std::string &outputWavPath, WavFormat outputFormat,
                             float masterGain, std::size_t blockSize,
                             const MasterLimiterParams &masterLimiter, const ReverbParams &reverb,
                             const ExportRange &range, const SmartReverbParams &smartReverb,
                             float styleIntensity) {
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
        tr->reverbSend =
            std::isfinite(spec.reverbSend) ? std::clamp(spec.reverbSend, 0.0f, 1.0f) : 0.0f;
        tr->role = spec.role;
        tr->dynamicEqBandCount = std::min(spec.dynamicEqBandCount, DynamicBiquadEQ::kMaxBands);
        for (std::size_t b = 0; b < tr->dynamicEqBandCount; ++b)
            tr->dynamicEqBands[b] = spec.dynamicEqBands[b];
        tr->unmaskMode = spec.unmaskMode;
        tr->staticCarveBandCount =
            std::min(spec.staticCarveBandCount, SidechainUnmasker::kMaxBands);
        for (std::size_t b = 0; b < tr->staticCarveBandCount; ++b)
            tr->staticCarveBands[b] = spec.staticCarveBands[b];
        tr->unmaskBandCount = std::min(spec.unmaskBandCount, SidechainUnmasker::kMaxBands);
        for (std::size_t b = 0; b < tr->unmaskBandCount; ++b)
            tr->unmaskBands[b] = spec.unmaskBands[b];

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
        tr->eqParams = spec.eq;
        if (tr->eqActive) {
            tr->eq.prepare(tr->reader.sampleRate());
            tr->eq.setParams(spec.eq);
        }

        // Non-destructive trim: skip the frames before the clip and stop after the
        // requested length. The source file itself is never modified.
        const std::size_t fileFrames = tr->reader.totalFrames();
        const std::size_t trim = std::min(spec.trimStartFrames, fileFrames);
        tr->trimOffset = trim;
        if (trim > 0 && !tr->reader.seekFrame(trim)) {
            result.error = "Failed to seek to trim offset in file: " + spec.wavPath;
            return result;
        }
        const std::size_t available = fileFrames - trim;
        tr->remainingFrames =
            spec.lengthFrames > 0 ? std::min(spec.lengthFrames, available) : available;

        readers.push_back(std::move(tr));
    }

    // Spec 013.1: the solo state drives both the export range and the send bus,
    // so it is computed once for the whole render. The audible rule mirrors the
    // real-time mixer: any solo -> the solo tracks only, otherwise the non-muted.
    const bool anySolo =
        std::any_of(readers.begin(), readers.end(), [](const auto &tr) { return tr->params.solo; });
    const auto audible = [&anySolo](const TrackReader &tr) {
        return anySolo ? tr.params.solo : !tr.params.muted;
    };

    std::size_t maxFrames = 0;
    if (range.autoRange) {
        // Auto: the export length comes from the audible clips only (muted tracks
        // stay silent and no longer stretch the rendered file).
        for (const auto &tr : readers) {
            if (!audible(*tr)) {
                continue;
            }
            if (tr->remainingFrames > std::numeric_limits<std::size_t>::max() - tr->startFrame) {
                result.error = "Track start frame is out of range";
                return result;
            }
            maxFrames = std::max(maxFrames, tr->startFrame + tr->remainingFrames);
        }
    } else {
        // Custom: the window [startFrame, endFrame) of the project timeline.
        // endFrame <= 0 means "to the end". Clips fully outside the window are
        // skipped, clips crossing a boundary are cut.
        std::size_t projectEnd = 0;
        for (const auto &tr : readers) {
            if (tr->remainingFrames > std::numeric_limits<std::size_t>::max() - tr->startFrame) {
                result.error = "Track start frame is out of range";
                return result;
            }
            projectEnd = std::max(projectEnd, tr->startFrame + tr->remainingFrames);
        }
        const std::int64_t windowStart = std::max<std::int64_t>(0, range.startFrame);
        const std::int64_t windowEnd =
            range.endFrame > 0
                ? std::min<std::int64_t>(range.endFrame, static_cast<std::int64_t>(projectEnd))
                : static_cast<std::int64_t>(projectEnd);
        if (projectEnd == 0) {
            result.error = "All input tracks are empty";
            return result;
        }
        if (windowEnd <= windowStart) {
            result.error = "Invalid export range: the range is empty";
            return result;
        }
        for (auto &tr : readers) {
            const std::int64_t clipStart = static_cast<std::int64_t>(tr->startFrame);
            const std::int64_t clipEnd = clipStart + static_cast<std::int64_t>(tr->remainingFrames);
            if (clipEnd <= windowStart || clipStart >= windowEnd) {
                tr->remainingFrames = 0;
                tr->exhausted = true;
                continue;
            }
            const std::int64_t audibleStart = std::max(clipStart, windowStart);
            const std::int64_t audibleEnd = std::min(clipEnd, windowEnd);
            const std::size_t skip = static_cast<std::size_t>(audibleStart - clipStart);
            tr->startFrame = static_cast<std::size_t>(audibleStart - windowStart);
            tr->remainingFrames = static_cast<std::size_t>(audibleEnd - audibleStart);
            if (skip > 0 && !tr->reader.seekFrame(tr->trimOffset + skip)) {
                result.error = "Failed to seek to the export range offset";
                return result;
            }
        }
        maxFrames = static_cast<std::size_t>(windowEnd - windowStart);
    }

    if (maxFrames == 0) {
        result.error = "All input tracks are empty";
        return result;
    }

    // Spec 009: the send bus is only active when the reverb is enabled and at
    // least one audible track sends something into it (muted tracks send
    // nothing, matching the real-time path).
    bool reverbActive = reverb.enabled || smartReverb.enabled;
    bool anySend = false;
    for (const auto &tr : readers) {
        const bool audible = anySolo ? tr->params.solo : !tr->params.muted;
        if (audible && tr->reverbSend > 0.0f) {
            anySend = true;
            break;
        }
    }
    reverbActive = reverbActive && anySend;

    SignalPath signalPath;
    signalPath.prepare(static_cast<double>(commonSampleRate));

    SmartReverbParams smartReverbParams = smartReverb;
    if (!smartReverbParams.enabled) {
        smartReverbParams.reverb = reverb;
    }

    WavWriter writer;
    if (!writer.open(outputWavPath, commonSampleRate, 2, outputFormat)) {
        result.error = "Failed to create output file: " + outputWavPath;
        return result;
    }

    const bool limiterActive = masterLimiter.enabled;
    (void)limiterActive;

    std::vector<TrackBufferView> trackViews;
    trackViews.resize(readers.size());

    std::vector<std::vector<float>> trackBuffers;
    trackBuffers.resize(readers.size());

    std::vector<TrackMixParams> mixParams;
    mixParams.reserve(readers.size());

    std::vector<float> outputBuffer(2 * blockSize);
    // Spec 009: preallocated stereo send bus accumulator, filled per block.
    std::vector<float> sendBuffer(2 * blockSize);

    float peakLinear = 0.0f;
    std::size_t totalFramesWritten = 0;

    // Spec 009: with an active reverb, keep rendering after the last clip so
    // the tail decays into the file. Stop when the tail drops below -72 dBFS
    // or after the +3.0 s cap, whichever comes first.
    const std::size_t tailCapFrames =
        static_cast<std::size_t>(static_cast<double>(commonSampleRate) * 3.0);
    const float tailThreshold = 0.000251188643f; // -72 dBFS
    bool tailFinished = false;

    std::size_t framesProcessed = 0;
    // Spec 009: hard cap for the tail render, so a slow decay still terminates.
    const std::size_t hardRenderLimit = reverbActive ? maxFrames + tailCapFrames : maxFrames;
    while (framesProcessed < hardRenderLimit && (framesProcessed < maxFrames || !tailFinished)) {
        const std::size_t framesThisBlock = std::min(blockSize, hardRenderLimit - framesProcessed);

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

            // Channel EQ is applied by SignalPath (Spec 014).

            view.data = buffer.data();
            view.channels = tr->reader.channels();
            view.numFrames = framesThisBlock;

            mixParams.push_back(tr->params);
        }

        // Reverb send bus is handled by SignalPath.

        // Build SignalPath tracks.
        std::vector<SignalPathTrack> spTracks(readers.size());
        for (std::size_t i = 0; i < readers.size(); ++i) {
            auto &tr = readers[i];
            auto &spt = spTracks[i];
            spt.trackIndex = i;
            spt.data = trackViews[i].data;
            spt.channels = static_cast<std::uint32_t>(trackViews[i].channels);
            spt.numFrames = framesThisBlock;
            spt.mix = mixParams[i];
            spt.eq = tr->eqParams;
            spt.eqActive = tr->eqActive;
            spt.role = tr->role;
            spt.reverbSend = tr->reverbSend;
            spt.dynamicEqBandCount = tr->dynamicEqBandCount;
            for (std::size_t b = 0; b < tr->dynamicEqBandCount; ++b)
                spt.dynamicEqBands[b] = tr->dynamicEqBands[b];
            spt.unmaskMode = tr->unmaskMode;
            spt.staticCarveBandCount = tr->staticCarveBandCount;
            for (std::size_t b = 0; b < tr->staticCarveBandCount; ++b)
                spt.staticCarveBands[b] = tr->staticCarveBands[b];
            spt.unmaskBandCount = tr->unmaskBandCount;
            for (std::size_t b = 0; b < tr->unmaskBandCount; ++b)
                spt.unmaskBands[b] = tr->unmaskBands[b];
        }

        signalPath.process(spTracks, outputBuffer.data(), framesThisBlock, masterGain,
                           masterLimiter, smartReverbParams, styleIntensity);

        // Tail handling: once clips are over, keep rendering until the reverb tail
        // drops below threshold (or the 3 s cap).
        if (reverbActive) {
            float wetPeak = 0.0f;
            for (std::size_t i = 0; i < 2 * framesThisBlock; ++i) {
                const float absVal = std::abs(outputBuffer[i]);
                if (absVal > wetPeak) {
                    wetPeak = absVal;
                }
            }
            if (framesProcessed + framesThisBlock >= maxFrames && wetPeak < tailThreshold) {
                tailFinished = true;
            }
        } else {
            if (framesProcessed + framesThisBlock >= maxFrames) {
                tailFinished = true;
            }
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
