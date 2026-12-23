#pragma once

#include "dsp/m5/KeysTailRenderer.h"
#include "dsp/m5/M5RenderWorker.h"
#include "dsp/m5/VoiceMasterMicroTuner.h"

namespace dsp::m5 {

// Offline preparation. The callback owns its configuration and can outlive
// the object used to construct it.
class M5RenderPreparation {
  public:
    static constexpr std::size_t kPcmSlots = 64;
    static constexpr std::size_t kTimelineSlots = 16;
    static constexpr std::uint32_t kMaxPcmPageFrames = 4096;
    static constexpr std::int32_t kSampleRate = 48000;
    static constexpr std::uint32_t kDefaultPrefetchFrames = 2 * kSampleRate;
    static constexpr std::uint64_t kWorkerWorkspaceBytes = 4ull * 1024 * 1024;

    struct Config {
        std::filesystem::path cacheRoot;
        M5RenderBudget budget{};
        std::uint32_t pcmPageFrames = kMaxPcmPageFrames;
        std::uint32_t timelinePageFrames = M5TimelineStore::kPageFrames;
        std::size_t partition = M5RenderSession::kMaxPartition;
        // Initial playback coverage in project samples, independent of DSP partition.
        std::uint32_t prefetchWindowFrames = kDefaultPrefetchFrames;
        // Zero uses the worker request generation.
        std::uint64_t residentGeneration = 0;
        // Zero uses identity.sourceRevision for the Keys send.
        std::uint64_t keysRevision = 0;
        MicroTunerConfig tuner{};
        KeysWetConfig wet = [] {
            KeysWetConfig config{};
            config.reverb.masterReverb.enabled = true;
            config.tailEnabled = true;
            return config;
        }();
    };

    explicit M5RenderPreparation(Config config) : config_(std::move(config)) {}
    // Shared by control-side capture and worker preflight. No allocation or PCM I/O.
    static bool validPcmRequest(const M5RenderWorkRequest &,
                                std::uint64_t residentGeneration = 0) noexcept;
    // Same storage estimate used by worker preflight, before applying limits.
    static M5RenderBudget reservation(const Config &, const M5RenderWorkRequest &,
                                      std::uint64_t *voiceDecisionBytes = nullptr) noexcept;
    void prepare(const M5RenderWorkRequest &, const std::atomic_bool &,
                 M5RenderWorker::CompletionSink) const noexcept;
    static M5RenderWorker::RenderFunction callback(Config);

  private:
    Config config_;
};

} // namespace dsp::m5
