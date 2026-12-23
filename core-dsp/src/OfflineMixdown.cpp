#include "dsp/OfflineMixdown.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dsp {

namespace {

class TemporaryExport {
  public:
    TemporaryExport() = default;
    TemporaryExport(const TemporaryExport &) = delete;
    TemporaryExport &operator=(const TemporaryExport &) = delete;

    bool create(const std::filesystem::path &destination) {
        auto pattern = (destination.parent_path() / ".mixdown-XXXXXX").string();
        // Reserve a private directory atomically so WavWriter can open its file
        // by name without colliding with another export.
        if (::mkdtemp(pattern.data()) == nullptr) {
            return false;
        }
        directory_ = std::move(pattern);
        path_ = std::filesystem::path(directory_) / "render.wav";
        return true;
    }

    ~TemporaryExport() {
        if (!directory_.empty()) {
            std::error_code error;
            if (!path_.empty()) {
                std::filesystem::remove(path_, error);
            }
            std::filesystem::remove(directory_, error);
        }
    }

    const std::filesystem::path &path() const noexcept { return path_; }

  private:
    std::string directory_;
    std::filesystem::path path_;
};

// Spec 009: the send bus applies the same equal-power pan law as the dry mix
// (see Mixer.cpp computePanGains), minus the master gain: the send is tapped
// post-fader, before the master stage. The wet return is multiplied by the
// master gain after the reverb.

struct TrackReader {
    WavReader reader;
    TrackMixParams params;
    // Settings for the clip-summed insert owned by SignalPath.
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
    M5KeysRole m5KeysRole = M5KeysRole::Riff;
    std::size_t trackKey = static_cast<std::size_t>(-1);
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
                             float styleIntensity, bool styleBypass,
                             std::uint32_t expectedSampleRate, const M5ExportSnapshot *m5Snapshot,
                             const std::atomic_bool *cancel) {
    MixdownResult result;
    if (m5Snapshot) {
        result.requested = ExportProcessing::M5;
        result.fallbackReason = m5::M5PathStatus::Invalid;
    }
    const auto cancelled = [&] {
        if (!cancel || !cancel->load(std::memory_order_relaxed))
            return false;
        result.error = "Export cancelled";
        result.fallbackReason = m5::M5PathStatus::Unavailable;
        return true;
    };
    if (cancelled())
        return result;

    if (m5Snapshot && !range.autoRange &&
        (range.startFrame < 0 || range.endFrame < 0 ||
         (range.endFrame > 0 && range.endFrame <= range.startFrame))) {
        result.error = "Invalid export range: expected a nonempty half-open window";
        return result;
    }

    if (tracks.empty()) {
        result.error = "No tracks provided for mixdown";
        return result;
    }

    if (blockSize == 0) {
        result.error = "Block size must be greater than zero";
        return result;
    }

    if (blockSize > SignalPath::kMaxFrames) {
        result.error = "Block size exceeds SignalPath capacity of " +
                       std::to_string(SignalPath::kMaxFrames) + " frames";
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
        if (cancelled())
            return result;
        auto tr = std::make_unique<TrackReader>();
        tr->params = spec.params;
        tr->startFrame = spec.startFrame;
        tr->reverbSend =
            std::isfinite(spec.reverbSend) ? std::clamp(spec.reverbSend, 0.0f, 1.0f) : 0.0f;
        tr->role = spec.role;
        tr->m5KeysRole = spec.m5KeysRole;
        std::size_t key = spec.trackIndex;
        if (key == static_cast<std::size_t>(-1))
            key = spec.trackId;
        if (key == static_cast<std::size_t>(-1))
            key = spec.trackSlot;
        if (key == static_cast<std::size_t>(-1))
            key = spec.stableTrackIndex;
        if (key == static_cast<std::size_t>(-1))
            key = spec.id;
        if (key == static_cast<std::size_t>(-1) && spec.sourceTrackIndex >= 0)
            key = static_cast<std::size_t>(spec.sourceTrackIndex);
        tr->trackKey = key;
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
            if (m5Snapshot)
                result.fallbackReason = m5::M5PathStatus::Unavailable;
            return result;
        }
        if (expectedSampleRate != 0 && tr->reader.sampleRate() != expectedSampleRate) {
            result.error = "Input WAV is not at the project sample rate: " + spec.wavPath;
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

    // Unique keys for clips that did not name a track (legacy one-clip-per-track).
    std::size_t nextKey = 0;
    for (const auto &tr : readers) {
        if (tr->trackKey != static_cast<std::size_t>(-1) && tr->trackKey >= nextKey) {
            nextKey = tr->trackKey + 1;
        }
    }
    for (auto &tr : readers) {
        if (tr->trackKey == static_cast<std::size_t>(-1)) {
            tr->trackKey = nextKey++;
        }
    }

    // Group clips that share a track key, so they are summed into one track buffer
    // before the signal path (live behaviour).
    std::vector<std::vector<std::size_t>> trackGroups;
    std::vector<std::size_t> groupOf(readers.size(), static_cast<std::size_t>(-1));
    for (std::size_t i = 0; i < readers.size(); ++i) {
        std::size_t g = trackGroups.size();
        for (std::size_t j = 0; j < trackGroups.size(); ++j) {
            if (readers[trackGroups[j].front()]->trackKey == readers[i]->trackKey) {
                g = j;
                break;
            }
        }
        if (g == trackGroups.size()) {
            trackGroups.emplace_back();
        }
        trackGroups[g].push_back(i);
        groupOf[i] = g;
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
    std::int64_t exportProjectStart = 0;
    if (range.autoRange) {
        // Auto: the export length comes from the audible clips only (muted tracks
        // stay silent and no longer stretch the rendered file).
        for (const auto &group : trackGroups) {
            const auto &first = readers[group.front()];
            if (!audible(*first)) {
                continue;
            }
            for (std::size_t idx : group) {
                const auto &tr = readers[idx];
                if (tr->remainingFrames >
                    std::numeric_limits<std::size_t>::max() - tr->startFrame) {
                    result.error = "Track start frame is out of range";
                    return result;
                }
                maxFrames = std::max(maxFrames, tr->startFrame + tr->remainingFrames);
            }
        }
    } else {
        // Custom: the window [startFrame, endFrame) of the project timeline.
        // endFrame <= 0 means "to the end". Clips fully outside the window are
        // skipped, clips crossing a boundary are cut.
        std::size_t projectEnd = 0;
        for (const auto &tr : readers) {
            constexpr auto maxFrame = static_cast<std::uint64_t>(INT64_MAX);
            if (tr->startFrame > maxFrame || tr->remainingFrames > maxFrame - tr->startFrame ||
                tr->remainingFrames > std::numeric_limits<std::size_t>::max() - tr->startFrame) {
                result.error = "Track start frame is out of range";
                return result;
            }
            projectEnd = std::max(projectEnd, tr->startFrame + tr->remainingFrames);
        }
        const std::int64_t windowStart = std::max<std::int64_t>(0, range.startFrame);
        exportProjectStart = windowStart;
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
    // A stereo RIFF WAV has at least four bytes per frame. Reject an impossible
    // timeline before allocating DSP state or writing billions of silent frames.
    if (maxFrames > (std::numeric_limits<std::uint32_t>::max() - 36U) / 4U) {
        result.error = "Export timeline exceeds RIFF capacity";
        return result;
    }

    // Spec 009: extend the file beyond the clip window only if an audible track
    // can feed the reverb. SignalPath advances the selected reverb on every block.
    SmartReverbParams smartReverbParams = smartReverb;
    if (!smartReverbParams.masterReverb.enabled) {
        smartReverbParams.masterReverb = reverb;
    }
    const auto reverbMode = effectiveReverbMode(smartReverbParams, styleBypass);
    bool anySend = false;
    for (const auto &group : trackGroups) {
        const auto &first = readers[group.front()];
        const bool audible = anySolo ? first->params.solo : !first->params.muted;
        if (audible && first->reverbSend > 0.0f) {
            anySend = true;
            break;
        }
    }
    const bool renderReverbTail = reverbMode != ReverbMode::Off && anySend;

    SignalPath signalPath;
    signalPath.prepare(static_cast<double>(commonSampleRate));
    signalPath.reset();
    std::optional<m5::PagedModulationProvider> m5ModulationProvider;
    std::optional<m5::PagedHarmonicProvider> m5HarmonicProvider;
    if (m5Snapshot != nullptr) {
        if (!m5Snapshot->valid || !m5Snapshot->config.enabled || !m5Snapshot->identity.valid() ||
            m5Snapshot->generation == 0 || m5Snapshot->startSample >= m5Snapshot->endSample ||
            m5Snapshot->identity.startSample != m5Snapshot->startSample ||
            m5Snapshot->identity.endSample != m5Snapshot->endSample ||
            m5Snapshot->identity.sampleRate != static_cast<std::int32_t>(commonSampleRate)) {
            result.error = "Invalid M5 export snapshot";
            return result;
        }
        // Validate the actual render window, after clamping the custom end to the project.
        if (exportProjectStart < m5Snapshot->startSample ||
            exportProjectStart >= m5Snapshot->endSample ||
            static_cast<std::uint64_t>(maxFrames) >
                static_cast<std::uint64_t>(m5Snapshot->endSample - exportProjectStart)) {
            result.error = "M5 preparation does not cover the export range";
            result.fallbackReason = m5::M5PathStatus::Missing;
            result.canSelectM4 = true;
            return result;
        }
        auto config = m5Snapshot->config;
        const auto &pcm = m5Snapshot->bass;
        const auto &wet = m5Snapshot->keysWet;
        const auto &modulation = m5Snapshot->modulation;
        const auto &harmonic = m5Snapshot->harmonic;
        const auto matchesPcm = [&](const auto &store, bool keysWet) {
            if (!store || !store->finalized())
                return false;
            const auto &stored = store->config();
            return m5::matchesM5PcmBacking(stored.identity, m5Snapshot->identity, keysWet) &&
                   stored.channels == 2 && stored.startSample == m5Snapshot->startSample &&
                   stored.endSample == m5Snapshot->endSample;
        };
        const auto matchesTimeline = [&](const auto &store, bool isModulation,
                                         std::uint64_t revision) {
            if (!store || !store->finalized())
                return false;
            const auto &stored = store->config();
            return store->isModulation() == isModulation && stored.revision == revision &&
                   stored.sampleRate == m5Snapshot->identity.sampleRate &&
                   stored.sourceLength == m5Snapshot->endSample - m5Snapshot->startSample;
        };
        if (!matchesPcm(pcm, false) ||
            (config.requireModulation &&
             !matchesTimeline(modulation, true, m5Snapshot->identity.modulation)) ||
            (config.requireHarmonic &&
             !matchesTimeline(harmonic, false, m5Snapshot->identity.harmonic)) ||
            (config.voiceProfile.enabled &&
             (!m5Snapshot->voiceDecisions ||
              !m5Snapshot->voiceDecisions->matches(m5Snapshot->identity))) ||
            (config.keysTailEnabled && (!matchesPcm(wet, true) || pcm == wet))) {
            result.error = "M5 export resources are unavailable";
            result.fallbackReason = m5::M5PathStatus::Missing;
            result.canSelectM4 = true;
            return result;
        }
        const auto bind = [](const m5::M5PcmStore &store) {
            const auto &config = store.config();
            const auto identity = config.identity.sourcePcm != 0 ? config.identity.sourcePcm
                                                                 : config.identity.sourceRevision;
            return m5::M5PreparedPcm{
                const_cast<m5::M5PcmStore *>(&store),
                [](void *context, std::int64_t sample, std::span<float> output) noexcept {
                    const auto &pcmStore = *static_cast<const m5::M5PcmStore *>(context);
                    switch (pcmStore.read(sample, output, pcmStore.config().identity)) {
                    case m5::M5CacheStatus::Ready:
                        return m5::M5PcmStatus::Ready;
                    case m5::M5CacheStatus::Missing:
                        return m5::M5PcmStatus::Missing;
                    case m5::M5CacheStatus::Stale:
                        return m5::M5PcmStatus::Stale;
                    case m5::M5CacheStatus::Invalid:
                        return m5::M5PcmStatus::Invalid;
                    default:
                        return m5::M5PcmStatus::Unavailable;
                    }
                },
                identity,
                identity,
                config.identity.sampleRate,
                config.startSample,
                config.endSample,
                true};
        };
        if (config.requireModulation)
            m5ModulationProvider.emplace(*modulation, m5Snapshot->startSample);
        if (config.requireHarmonic)
            m5HarmonicProvider.emplace(*harmonic, m5Snapshot->startSample);
        config.projectSample = exportProjectStart;
        if (m5Snapshot->tunedKeys)
            config.tunedKeys = bind(*pcm);
        else
            config.tunedBass = bind(*pcm);
        config.keysTail = {};
        if (config.keysTailEnabled)
            config.keysTail = bind(*wet);
        config.modulation = m5ModulationProvider ? &*m5ModulationProvider : nullptr;
        config.harmonic = m5HarmonicProvider ? &*m5HarmonicProvider : nullptr;
        config.voiceDecisionTimeline = m5Snapshot->voiceDecisions.get();
        config.modulationRevision = m5Snapshot->identity.modulation;
        config.harmonicRevision = m5Snapshot->identity.harmonic;
        if (!signalPath.configureM5(config) || !signalPath.m5Applied()) {
            result.error = "M5 export configuration is invalid";
            result.fallbackReason = signalPath.m5Status();
            if (result.fallbackReason == m5::M5PathStatus::Disabled)
                result.fallbackReason = m5::M5PathStatus::Invalid;
            return result;
        }
        result.fallbackReason = m5::M5PathStatus::Unavailable;
    }

    TemporaryExport temporary;
    WavWriter writer;
    if (!temporary.create(outputWavPath) ||
        !writer.open(temporary.path(), commonSampleRate, 2, outputFormat)) {
        result.error = "Failed to create output file: " + outputWavPath;
        return result;
    }

    std::vector<std::vector<float>> trackBuffers;
    trackBuffers.resize(trackGroups.size());

    std::vector<float> outputBuffer(2 * blockSize);

    float peakLinear = 0.0f;
    std::size_t totalFramesWritten = 0;

    // Spec 009: with an active reverb, keep rendering after the last clip so
    // the tail decays into the file. Stop when the tail drops below -72 dBFS
    // or after the +3.0 s cap, whichever comes first.
    const std::size_t tailCapFrames =
        static_cast<std::size_t>(static_cast<double>(commonSampleRate) * 3.0);
    const float tailThreshold = 0.000251188643f; // -72 dBFS
    bool tailFinished = false;
    std::size_t quietTailFrames = 0;

    std::size_t framesProcessed = 0;
    const auto latency = static_cast<std::size_t>(signalPath.m5LatencySamples());
    const auto postRoll = latency + (renderReverbTail ? tailCapFrames : 0);
    if (maxFrames > std::numeric_limits<std::size_t>::max() - postRoll ||
        (m5Snapshot && postRoll > static_cast<std::uint64_t>(
                                      std::numeric_limits<std::int64_t>::max() -
                                      exportProjectStart - static_cast<std::int64_t>(maxFrames)))) {
        result.error = "Export render range is too long";
        return result;
    }
    const auto alignedEnd = maxFrames + latency;
    const auto hardRenderLimit = maxFrames + postRoll;
    while (framesProcessed < hardRenderLimit && !tailFinished) {
        if (cancelled())
            return result;
        if (m5Snapshot && framesProcessed == maxFrames)
            signalPath.beginM5PostRoll();
        std::size_t framesThisBlock = std::min(blockSize, hardRenderLimit - framesProcessed);
        if (m5Snapshot && framesProcessed < maxFrames)
            framesThisBlock = std::min(framesThisBlock, maxFrames - framesProcessed);
        if (m5Snapshot && framesProcessed < alignedEnd)
            framesThisBlock = std::min(framesThisBlock, alignedEnd - framesProcessed);

        std::vector<SignalPathTrack> spTracks(trackGroups.size());

        // Preallocate clip read buffer.
        std::vector<float> clipBuffer;

        for (std::size_t g = 0; g < trackGroups.size(); ++g) {
            const auto &group = trackGroups[g];
            const auto &firstReader = readers[group.front()];

            // Determine channel count for this track.
            std::size_t channels = firstReader->reader.channels();
            if (channels == 0)
                channels = 2;
            if (channels > 2)
                channels = 2;
            for (std::size_t idx : group) {
                const std::size_t c = readers[idx]->reader.channels();
                if (c == 0 || c > 2 || c != channels) {
                    channels = 2;
                }
            }

            auto &buffer = trackBuffers[g];
            if (buffer.size() < framesThisBlock * channels) {
                buffer.resize(framesThisBlock * channels);
            }
            std::fill_n(buffer.data(), framesThisBlock * channels, 0.0f);

            const std::size_t blockEnd = framesProcessed + framesThisBlock;
            for (std::size_t idx : group) {
                auto &tr = readers[idx];
                if (tr->exhausted)
                    continue;
                if (!(blockEnd > tr->startFrame))
                    continue;

                const std::size_t clipChannels = tr->reader.channels();
                const std::size_t stdChannels =
                    (clipChannels == 0) ? 1 : (clipChannels > 2 ? 2 : clipChannels);

                const std::size_t destFrame =
                    framesProcessed >= tr->startFrame ? 0 : tr->startFrame - framesProcessed;
                const std::size_t framesWanted =
                    std::min(framesThisBlock - destFrame, tr->remainingFrames);
                if (framesWanted == 0)
                    continue;

                const std::size_t needed = framesWanted * stdChannels;
                if (clipBuffer.size() < needed)
                    clipBuffer.resize(needed);
                const std::size_t framesRead =
                    tr->reader.readFrames(clipBuffer.data(), framesWanted);
                if (framesRead < framesWanted) {
                    result.error = "Short read from input file: " + tracks[idx].wavPath +
                                   " (read " + std::to_string(framesRead) + " of " +
                                   std::to_string(framesWanted) +
                                   " requested frames after writing " +
                                   std::to_string(totalFramesWritten) + ")";
                    return result;
                }
                tr->remainingFrames -= framesRead;

                // Sum clip into track buffer (convert mono<->track channels).
                for (std::size_t f = 0; f < framesRead; ++f) {
                    if (stdChannels == 1 && channels == 1) {
                        buffer[(destFrame + f)] += clipBuffer[f];
                    } else if (stdChannels == 1 && channels == 2) {
                        const float sample = clipBuffer[f];
                        buffer[2 * (destFrame + f)] += sample;
                        buffer[2 * (destFrame + f) + 1] += sample;
                    } else if (stdChannels == 2 && channels == 2) {
                        buffer[2 * (destFrame + f)] += clipBuffer[2 * f];
                        buffer[2 * (destFrame + f) + 1] += clipBuffer[2 * f + 1];
                    } else if (stdChannels == 2 && channels == 1) {
                        buffer[destFrame + f] += 0.5f * (clipBuffer[2 * f] + clipBuffer[2 * f + 1]);
                    }
                }
            }

            auto &spt = spTracks[g];
            spt.trackIndex = g;
            spt.data = buffer.data();
            spt.channels = static_cast<std::uint32_t>(channels);
            spt.numFrames = framesThisBlock;
            spt.mix = firstReader->params;
            spt.eq = firstReader->eqParams;
            spt.eqActive = firstReader->eqActive;
            spt.role = firstReader->role;
            spt.m5KeysRole = firstReader->m5KeysRole;
            spt.reverbSend = firstReader->reverbSend;
            spt.dynamicEqBandCount = firstReader->dynamicEqBandCount;
            for (std::size_t b = 0; b < firstReader->dynamicEqBandCount; ++b)
                spt.dynamicEqBands[b] = firstReader->dynamicEqBands[b];
            spt.unmaskMode = firstReader->unmaskMode;
            spt.staticCarveBandCount = firstReader->staticCarveBandCount;
            for (std::size_t b = 0; b < firstReader->staticCarveBandCount; ++b)
                spt.staticCarveBands[b] = firstReader->staticCarveBands[b];
            spt.unmaskBandCount = firstReader->unmaskBandCount;
            for (std::size_t b = 0; b < firstReader->unmaskBandCount; ++b)
                spt.unmaskBands[b] = firstReader->unmaskBands[b];
        }

        if (m5Snapshot)
            signalPath.setM5ProjectSample(exportProjectStart +
                                          static_cast<std::int64_t>(framesProcessed));
        signalPath.process(spTracks, outputBuffer.data(), framesThisBlock, masterGain,
                           masterLimiter, smartReverbParams, styleIntensity, styleBypass);
        if (m5Snapshot && signalPath.m5Status() != m5::M5PathStatus::Ready) {
            result.error = "M5 export lost a prepared resource";
            result.fallbackReason = signalPath.m5Status();
            result.canSelectM4 = true;
            return result;
        }

        const auto skip =
            framesProcessed < latency ? std::min(framesThisBlock, latency - framesProcessed) : 0;
        auto framesToWrite = framesThisBlock - skip;
        const auto *samples = outputBuffer.data() + 2 * skip;
        if (renderReverbTail && m5Snapshot && framesProcessed >= alignedEnd) {
            // The first quiet block can precede the first reflection. End
            // after a quiet interval, at the same frame for any block size.
            for (std::size_t frame = 0; frame < framesToWrite; ++frame) {
                const auto amplitude =
                    std::max(std::abs(samples[2 * frame]), std::abs(samples[2 * frame + 1]));
                quietTailFrames = amplitude < tailThreshold ? quietTailFrames + 1 : 0;
                if (quietTailFrames >= commonSampleRate / 4) {
                    framesToWrite = frame + 1;
                    tailFinished = true;
                    break;
                }
            }
        }
        float blockPeak = 0.0f;
        for (std::size_t i = 0; i < 2 * framesToWrite; ++i)
            blockPeak = std::max(blockPeak, std::abs(samples[i]));
        peakLinear = std::max(peakLinear, blockPeak);
        if (renderReverbTail && !m5Snapshot && framesProcessed + framesThisBlock >= alignedEnd)
            tailFinished = blockPeak < tailThreshold;

        if (framesToWrite != 0 && !writer.writeFrames(samples, framesToWrite)) {
            result.error = "Failed to write to output file";
            return result;
        }

        totalFramesWritten += framesToWrite;
        framesProcessed += framesThisBlock;
    }

    if (!writer.close()) {
        result.error = "Failed to finalize output file";
        return result;
    }

    if (cancelled())
        return result;

    std::error_code publishError;
    std::filesystem::rename(temporary.path(), outputWavPath, publishError);
    if (publishError) {
        result.error =
            "Failed to publish output file: " + outputWavPath + ": " + publishError.message();
        return result;
    }

    result.ok = true;
    result.framesWritten = totalFramesWritten;
    result.sampleRate = commonSampleRate;
    result.peakLinear = peakLinear;
    result.effective = result.requested;
    if (m5Snapshot) {
        result.fallbackReason = m5::M5PathStatus::Disabled;
        result.bundleIdentity = m5Snapshot->identity;
        result.bundleGeneration = m5Snapshot->generation;
        result.effectiveConfigurationIdentity = m5Snapshot->configurationIdentity;
    }
    return result;
}

} // namespace dsp
