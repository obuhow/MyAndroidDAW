#pragma once

#include "dsp/m5/M5CacheStore.h"
#include "dsp/m5/M5ControlProvider.h"
#include "dsp/m5/M5PagePool.h"
#include "dsp/m5/M5Prefetch.h"
#include "dsp/m5/M5RenderIdentity.h"
#include "dsp/m5/M5TimelineStore.h"
#include "dsp/m5/RenderedWetTimeline.h"
#include "dsp/m5/VoiceProfileProjection.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

namespace dsp::m5 {

enum class M5RenderStream : std::uint8_t { Pcm, Modulation, Harmonic, KeysWet };

enum class M5CompletionStatus : std::uint8_t { Ready, Cancelled, Failed, ResourceLimited };

// A finalized resource is the ownership boundary between the worker and the
// published bundle.  A Ready completion must carry one of these handles; a
// metadata record alone can never make a bundle publishable.
class M5FinalizedResource {
  public:
    struct Metadata {
        M5RenderStream stream = M5RenderStream::Pcm;
        std::uint64_t dependencyIdentity = 0;
        std::int32_t sampleRate = 0;
        std::int64_t startSample = 0;
        std::int64_t endSample = 0;
        std::uint64_t residentBytes = 0;
    };

    explicit M5FinalizedResource(Metadata metadata) noexcept : metadata_(metadata) {}
    virtual ~M5FinalizedResource() = default;
    M5FinalizedResource(const M5FinalizedResource &) = delete;
    M5FinalizedResource &operator=(const M5FinalizedResource &) = delete;

    const Metadata &metadata() const noexcept { return metadata_; }
    virtual bool finalized() const noexcept = 0;

  private:
    friend class M5RenderCoordinator;
    friend class M5RenderWorker;
    friend class M5RenderBundle;
    std::shared_ptr<const M5MemoryReservation> memoryReservation_;
    std::shared_ptr<const M5DiskReservation> diskReservation_;
    Metadata metadata_;
};

// Owns the request-scoped cache directory.  Finalized resources keep this
// object alive so that a published bundle cannot outlive its backing files.
class M5CacheDirectory final {
  public:
    explicit M5CacheDirectory(const std::filesystem::path &path,
                              std::shared_ptr<const M5DiskReservation> reservation = {},
                              M5MetadataAllocator<char> allocator = {})
        : path_(path.c_str(), allocator), diskReservation_(std::move(reservation)) {}
    ~M5CacheDirectory();
    M5CacheDirectory(const M5CacheDirectory &) = delete;
    M5CacheDirectory &operator=(const M5CacheDirectory &) = delete;
    bool create();
    // Preparation only, before publication. Release the disk charge only after
    // the file has been removed.
    bool removePreparationFile(const std::filesystem::path &name, std::uint64_t reservedBytes);
    std::filesystem::path path() const { return path_.c_str(); }
    M5MetadataAllocator<char> allocator() const noexcept { return path_.get_allocator(); }

  private:
    M5CachePath path_;
    std::shared_ptr<const M5DiskReservation> diskReservation_;
    bool created_ = false;
};

// Live and Export share the finalized store and its cache directory. Live alone
// owns the resident page pool, prefetch state and resident control providers.
template <class Store> struct M5BackingStore {
    std::shared_ptr<M5CacheDirectory> directory;
    Store store;

    static std::shared_ptr<const Store> pin(Store store,
                                            std::shared_ptr<M5CacheDirectory> directory) {
        auto backing = std::allocate_shared<M5BackingStore>(directory ? directory->allocator()
                                                                      : M5MetadataAllocator<char>{},
                                                            directory, std::move(store));
        auto *value = &backing->store;
        return {std::move(backing), value};
    }
};

struct M5PreparedBackings {
    std::shared_ptr<const M5PcmStore> bass;
    std::shared_ptr<const M5PcmStore> keysWet;
    std::shared_ptr<const M5TimelineStore> modulation;
    std::shared_ptr<const M5TimelineStore> harmonic;
};

// Small in-memory resource used by control-plane callers and deterministic
// tests. Production workers use the typed store resources below.
class M5MemoryResource final : public M5FinalizedResource {
  public:
    explicit M5MemoryResource(Metadata metadata) : M5FinalizedResource(metadata) {}
    M5MemoryResource(Metadata metadata, std::vector<std::byte> bytes)
        : M5FinalizedResource(metadata), bytes_(std::move(bytes)) {}
    bool finalized() const noexcept override { return true; }
    const std::vector<std::byte> &bytes() const noexcept { return bytes_; }

  private:
    std::vector<std::byte> bytes_;
};

class M5PcmResource : public M5FinalizedResource {
  public:
    M5PcmResource(Metadata metadata, M5PcmStore store, std::unique_ptr<M5PagePool> pool,
                  std::unique_ptr<M5Prefetch> prefetch, std::shared_ptr<M5CacheDirectory> directory,
                  std::uint64_t generation, std::uint32_t initialWindowFrames)
        : M5PcmResource(metadata, M5BackingStore<M5PcmStore>::pin(std::move(store), directory),
                        std::move(pool), std::move(prefetch), generation, initialWindowFrames) {}
    M5PcmResource(Metadata metadata, std::shared_ptr<const M5PcmStore> store,
                  std::unique_ptr<M5PagePool> pool, std::unique_ptr<M5Prefetch> prefetch,
                  std::uint64_t generation, std::uint32_t initialWindowFrames)
        : M5FinalizedResource(metadata), backing_(std::move(store)), pool_(std::move(pool)),
          prefetch_(std::move(prefetch)), generation_(generation),
          initialWindowFrames_(initialWindowFrames) {}
    bool finalized() const noexcept override { return store().valid() && store().finalized(); }
    const M5PcmStore &store() const noexcept { return *backing_; }
    std::shared_ptr<const M5PcmStore> pinStore() const noexcept { return backing_; }
    M5PagePool *pagePool() const noexcept { return pool_.get(); }
    M5Prefetch *prefetch() noexcept { return prefetch_.get(); }
    std::uint64_t residentGeneration() const noexcept { return generation_; }
    std::uint32_t initialWindowFrames() const noexcept { return initialWindowFrames_; }
    bool initialWindowResident() const noexcept;
    M5PrefetchStatus servicePlaybackWindow(std::int64_t startSample,
                                           std::uint32_t frames) const noexcept;

  private:
    std::shared_ptr<const M5PcmStore> backing_;
    std::unique_ptr<M5PagePool> pool_;
    std::unique_ptr<M5Prefetch> prefetch_;
    std::uint64_t generation_ = 0;
    std::uint32_t initialWindowFrames_;
};

class M5TimelineResource final : public M5FinalizedResource {
  public:
    M5TimelineResource(Metadata metadata, M5TimelineStore store, std::unique_ptr<M5PagePool> pool,
                       std::unique_ptr<M5Prefetch> prefetch,
                       std::shared_ptr<M5CacheDirectory> directory,
                       std::unique_ptr<ModulationControlProvider> modulation,
                       std::unique_ptr<HarmonicControlProvider> harmonic, std::uint64_t generation,
                       std::uint32_t initialWindowFrames)
        : M5TimelineResource(metadata,
                             M5BackingStore<M5TimelineStore>::pin(std::move(store), directory),
                             std::move(pool), std::move(prefetch), std::move(modulation),
                             std::move(harmonic), generation, initialWindowFrames) {}
    M5TimelineResource(Metadata metadata, std::shared_ptr<const M5TimelineStore> store,
                       std::unique_ptr<M5PagePool> pool, std::unique_ptr<M5Prefetch> prefetch,
                       std::unique_ptr<ModulationControlProvider> modulation,
                       std::unique_ptr<HarmonicControlProvider> harmonic, std::uint64_t generation,
                       std::uint32_t initialWindowFrames,
                       std::shared_ptr<const VoiceProfileDecisionTimeline> voiceDecisions = {})
        : M5FinalizedResource(metadata), backing_(std::move(store)), pool_(std::move(pool)),
          prefetch_(std::move(prefetch)), modulation_(std::move(modulation)),
          harmonic_(std::move(harmonic)), generation_(generation),
          initialWindowFrames_(initialWindowFrames), voiceDecisions_(std::move(voiceDecisions)) {}
    bool finalized() const noexcept override { return store().valid() && store().finalized(); }
    const M5TimelineStore &store() const noexcept { return *backing_; }
    std::shared_ptr<const M5TimelineStore> pinStore() const noexcept { return backing_; }
    M5PagePool *pagePool() const noexcept { return pool_.get(); }
    M5Prefetch *prefetch() noexcept { return prefetch_.get(); }
    const ModulationControlProvider *modulationProvider() const noexcept {
        return modulation_.get();
    }
    const HarmonicControlProvider *harmonicProvider() const noexcept { return harmonic_.get(); }
    const VoiceProfileDecisionTimeline *voiceDecisions() const noexcept {
        return voiceDecisions_.get();
    }
    std::shared_ptr<const VoiceProfileDecisionTimeline> pinVoiceDecisions() const noexcept {
        return voiceDecisions_;
    }
    std::uint64_t residentGeneration() const noexcept { return generation_; }
    std::uint32_t initialWindowFrames() const noexcept { return initialWindowFrames_; }
    bool initialWindowResident() const noexcept;
    M5PrefetchStatus servicePlaybackWindow(std::int64_t startSample,
                                           std::uint32_t frames) const noexcept;

  private:
    std::uint64_t frameAt(std::int64_t sample) const noexcept;

    std::shared_ptr<const M5TimelineStore> backing_;
    std::unique_ptr<M5PagePool> pool_;
    std::unique_ptr<M5Prefetch> prefetch_;
    std::unique_ptr<ModulationControlProvider> modulation_;
    std::unique_ptr<HarmonicControlProvider> harmonic_;
    std::uint64_t generation_ = 0;
    std::uint32_t initialWindowFrames_;
    std::shared_ptr<const VoiceProfileDecisionTimeline> voiceDecisions_;
};

class M5WetResource final : public M5PcmResource {
  public:
    M5WetResource(Metadata metadata, RenderedWetIdentity identity, M5PcmStore store,
                  std::unique_ptr<M5PagePool> pool, std::unique_ptr<M5Prefetch> prefetch,
                  std::shared_ptr<M5CacheDirectory> directory, std::uint64_t generation,
                  std::uint32_t initialWindowFrames)
        : M5PcmResource(metadata, std::move(store), std::move(pool), std::move(prefetch),
                        std::move(directory), generation, initialWindowFrames),
          identity_(identity) {}
    M5WetResource(Metadata metadata, RenderedWetIdentity identity,
                  std::shared_ptr<const M5PcmStore> store, std::unique_ptr<M5PagePool> pool,
                  std::unique_ptr<M5Prefetch> prefetch, std::uint64_t generation,
                  std::uint32_t initialWindowFrames)
        : M5PcmResource(metadata, std::move(store), std::move(pool), std::move(prefetch),
                        generation, initialWindowFrames),
          identity_(identity) {}
    const RenderedWetIdentity &identity() const noexcept { return identity_; }

  private:
    RenderedWetIdentity identity_;
};

struct M5StreamCompletion {
    M5RenderIdentity identity{};
    std::uint64_t requestGeneration = 0;
    M5RenderStream stream = M5RenderStream::Pcm;
    std::uint64_t dependencyIdentity = 0;
    std::int32_t sampleRate = 0;
    std::int64_t startSample = 0;
    std::int64_t endSample = 0;
    M5CompletionStatus status = M5CompletionStatus::Failed;
    std::unique_ptr<M5FinalizedResource> resource;
};

class M5RenderBundle {
  public:
    enum class Readiness : std::uint8_t { Pending, Ready, Cancelled, Failed, Stale };

    M5RenderBundle(M5RenderIdentity identity, std::uint32_t requiredStreams,
                   std::int64_t startSample, std::int64_t endSample) noexcept
        : identity_(identity), requiredStreams_(requiredStreams), start_(startSample),
          end_(endSample) {
        if (!identity_.valid() || requiredStreams_ == 0 || end_ < start_)
            readiness_ = Readiness::Failed;
    }
    M5RenderBundle(M5RenderBundle &&) = delete;
    M5RenderBundle &operator=(M5RenderBundle &&) = delete;
    M5RenderBundle(const M5RenderBundle &) = delete;
    M5RenderBundle &operator=(const M5RenderBundle &) = delete;

    // Validates identity, generation, range, format, dependency and finalized
    // ownership before accepting a completion. Duplicate and unexpected stream
    // bits are rejected by the coordinator before this method is called.
    bool accept(M5StreamCompletion completion) noexcept;
    // Compatibility helper for the storage smoke test. It still creates and
    // stores a real finalized resource; it is not a count-only publication.
    bool markStreamComplete() noexcept;
    void cancel() noexcept {
        if (readiness_ == Readiness::Pending)
            readiness_ = Readiness::Cancelled;
    }
    void fail() noexcept {
        if (readiness_ == Readiness::Pending)
            readiness_ = Readiness::Failed;
    }
    void stale() noexcept {
        if (readiness_ == Readiness::Pending)
            readiness_ = Readiness::Stale;
    }

    const M5RenderIdentity &identity() const noexcept { return identity_; }
    Readiness readiness() const noexcept { return readiness_; }
    std::uint32_t completedStreams() const noexcept { return completedCount_; }
    std::uint32_t completedMask() const noexcept { return completedMask_; }
    std::uint32_t requiredStreams() const noexcept { return requiredStreams_; }
    bool matches(const M5RenderIdentity &identity) const noexcept { return identity_ == identity; }
    std::int64_t startSample() const noexcept { return start_; }
    std::int64_t endSample() const noexcept { return end_; }
    const M5FinalizedResource *resource(M5RenderStream stream) const noexcept;
    [[nodiscard]] std::shared_ptr<const M5FinalizedResource>
    sharedResource(M5RenderStream stream) const noexcept;
    [[nodiscard]] std::shared_ptr<const VoiceProfileDecisionTimeline>
    sharedVoiceDecisions() const noexcept;
    const M5PcmResource *pcmResource() const noexcept;
    const M5TimelineResource *timelineResource() const noexcept;
    const M5TimelineResource *timelineResource(M5RenderStream stream) const noexcept;
    const M5WetResource *wetResource() const noexcept;
    // Non-RT, serialized producer. The caller keeps the bundle alive and
    // includes the current read range in the window while playback is active.
    // Retry QueueFull after outstanding reads finish. A window spanning more
    // pages than a pool can hold must be split by the caller.
    M5PrefetchStatus servicePlaybackWindow(std::int64_t startSample,
                                           std::uint32_t frames) const noexcept;

  private:
    friend class M5RenderCoordinator;
    bool acceptRetainingRejected(M5StreamCompletion &completion) noexcept;
    static std::uint32_t bit(M5RenderStream stream) noexcept;

    M5RenderIdentity identity_;
    std::uint32_t requiredStreams_;
    std::uint32_t completedMask_ = 0;
    std::uint32_t completedCount_ = 0;
    std::int64_t start_;
    std::int64_t end_;
    Readiness readiness_ = Readiness::Pending;
    static constexpr std::size_t kResourceSlots = 4;
    static constexpr std::size_t resourceIndex(M5RenderStream stream) noexcept {
        return static_cast<std::size_t>(stream);
    }
    std::array<std::shared_ptr<const M5FinalizedResource>, kResourceSlots> resources_{};
    std::array<std::optional<M5MemoryResource>, kResourceSlots> compatibilityResources_{};
};

} // namespace dsp::m5
