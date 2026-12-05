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

constexpr float kPi = 3.14159265358979323846f;

// Spec 009: the send bus applies the same equal-power pan law as the dry mix
// (see Mixer.cpp computePanGains), minus the master gain: the send is tapped
// post-fader, before the master stage. The wet return is multiplied by the
// master gain after the reverb.
struct SendPanGains {
    float left;
    float right;
};

inline SendPanGains computeSendPanGains(float pan) noexcept {
    pan = std::clamp(pan, -1.0f, 1.0f);
    const float theta = (pan + 1.0f) * kPi / 4.0f;
    return {std::cos(theta), std::sin(theta)};
}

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
    // File offset the reader is parked at (trim, Spec 006); a custom export range
    // (Spec 013.1) seeks further from here when it cuts into a crossing clip.
    std::size_t trimOffset = 0;
    bool exhausted = false;
    // Post-fader reverb send (Spec 009), clamped to 0..1.
    float reverbSend = 0.0f;
};

} // namespace

MixdownResult exportMixToWav(std::span<const MixdownTrackSpec> tracks,
                             const std::string &outputWavPath, WavFormat outputFormat,
                             float masterGain, std::size_t blockSize,
                             const MasterLimiterParams &masterLimiter, const ReverbParams &reverb,
                             const ExportRange &range) {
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
    bool reverbActive = reverb.enabled;
    bool anySend = false;
    for (const auto &tr : readers) {
        const bool audible = anySolo ? tr->params.solo : !tr->params.muted;
        if (audible && tr->reverbSend > 0.0f) {
            anySend = true;
            break;
        }
    }
    reverbActive = reverbActive && anySend;

    StereoReverb sendReverb;
    if (reverbActive) {
        sendReverb.prepare(static_cast<double>(commonSampleRate));
        sendReverb.setParams(reverb);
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

        std::fill_n(sendBuffer.data(), 2 * framesThisBlock, 0.0f);
        if (reverbActive) {
            // Spec 009: accumulate the post-fader send bus. The mute / solo /
            // gain / pan logic mirrors Mixer::mixBlock exactly (without the
            // master gain), so the export stays sample-identical to the
            // real-time engine path.
            bool anySolo = false;
            for (const auto &param : mixParams) {
                if (param.solo) {
                    anySolo = true;
                    break;
                }
            }

            for (std::size_t trackIdx = 0; trackIdx < readers.size(); ++trackIdx) {
                const auto &tr = readers[trackIdx];
                const auto &param = mixParams[trackIdx];
                const auto &view = trackViews[trackIdx];

                if (view.data == nullptr || view.channels == 0 || view.channels > 2) {
                    continue;
                }

                const bool isActive = anySolo ? param.solo : !param.muted;
                if (!isActive) {
                    continue;
                }

                const float trackGain =
                    (param.gain >= 0.0f && std::isfinite(param.gain)) ? param.gain : 0.0f;
                const float send = tr->reverbSend;
                if (trackGain == 0.0f || send == 0.0f) {
                    continue;
                }

                const auto gains = computeSendPanGains(param.pan);
                const float gainLeft = trackGain * send * gains.left;
                const float gainRight = trackGain * send * gains.right;

                if (view.channels == 1) {
                    for (std::size_t frame = 0; frame < framesThisBlock; ++frame) {
                        const float sample = view.data[frame];
                        const std::size_t idx = 2 * frame;
                        sendBuffer[idx] += sample * gainLeft;
                        sendBuffer[idx + 1] += sample * gainRight;
                    }
                } else if (view.channels == 2) {
                    for (std::size_t frame = 0; frame < framesThisBlock; ++frame) {
                        const std::size_t idx = 2 * frame;
                        sendBuffer[idx] += view.data[idx] * gainLeft;
                        sendBuffer[idx + 1] += view.data[idx + 1] * gainRight;
                    }
                }
            }

            // 100 % wet processing; the buffer is zeroed when disabled.
            sendReverb.processWetStereoInPlace(sendBuffer.data(), framesThisBlock);
        }

        mixer.mixBlock(trackViews, mixParams, outputBuffer.data(), framesThisBlock);

        // Spec 009: the wet return is scaled by the master gain and added to
        // the dry mix before the limiter, exactly like the engine path.
        if (reverbActive) {
            float wetPeak = 0.0f;
            for (std::size_t i = 0; i < 2 * framesThisBlock; ++i) {
                const float wet = sendBuffer[i] * masterGain;
                outputBuffer[i] += wet;
                const float absWet = std::abs(wet);
                if (absWet > wetPeak) {
                    wetPeak = absWet;
                }
            }
            // Once the clips are over, only the decaying tail is rendered.
            if (framesProcessed >= maxFrames && wetPeak < tailThreshold) {
                tailFinished = true;
            }
        } else {
            // No reverb: stop as soon as the clips are over.
            if (framesProcessed >= maxFrames) {
                tailFinished = true;
            }
        }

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
