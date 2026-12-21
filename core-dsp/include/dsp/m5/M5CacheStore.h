#pragma once

#include "dsp/m5/M5MemoryReservation.h"
#include "dsp/m5/M5RenderIdentity.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace dsp::m5 {

enum class M5CacheStatus : std::uint8_t {
    Ready,
    Missing,
    Stale,
    ResourceLimited,
    Cancelled,
    Invalid,
    IoError
};

struct M5PcmConfig {
    M5RenderIdentity identity{};
    std::uint32_t stream = 0;
    std::uint32_t channels = 2;
    std::uint32_t pageFrames = 4096;
    std::int64_t startSample = 0;
    std::int64_t endSample = 0;
};

class M5PcmStore {
  public:
    static constexpr std::uint32_t kFormatVersion = 1;
    M5PcmStore() = default;
    ~M5PcmStore();
    M5PcmStore(const M5PcmStore &) = delete;
    M5PcmStore &operator=(const M5PcmStore &) = delete;
    M5PcmStore(M5PcmStore &&) noexcept;
    M5PcmStore &operator=(M5PcmStore &&) noexcept;
    static M5PcmStore create(const std::filesystem::path &, const M5PcmConfig &,
                             std::string *error = nullptr, M5MetadataAllocator<char> = {});
    static M5PcmStore open(const std::filesystem::path &, std::string *error = nullptr);
    bool append(std::span<const float> interleaved, std::string *error = nullptr);
    // Non-RT builder for overlapping contributions. A sized, zero-filled payload
    // is written in place, then published with the same finalize() as append.
    bool beginAccumulation();
    bool accumulate(std::int64_t startSample, std::span<const float> interleaved,
                    std::span<float> scratch);
    bool finalize(std::string *error = nullptr);
    M5CacheStatus read(std::int64_t startSample, std::span<float> output,
                       const M5RenderIdentity &expected) const noexcept;
    bool valid() const noexcept { return valid_; }
    bool finalized() const noexcept { return finalized_; }
    std::uint64_t frameCount() const noexcept { return frameCount_; }
    std::uint64_t serializedBytes() const noexcept;
    bool backingFileMatches() const;
    const M5PcmConfig &config() const noexcept { return config_; }

  private:
    explicit M5PcmStore(M5CachePath path) noexcept : path_(std::move(path)) {}
    M5CachePath path_;
    M5PcmConfig config_{};
    std::uint64_t frameCount_ = 0;
    bool valid_ = false;
    bool finalized_ = false;
};

class M5Quota {
  public:
    explicit M5Quota(std::uint64_t limitBytes) noexcept : limit_(limitBytes) {}
    bool reserve(std::uint64_t bytes) noexcept;
    void release(std::uint64_t bytes) noexcept;
    std::uint64_t used() const noexcept { return used_; }
    std::uint64_t limit() const noexcept { return limit_; }

  private:
    std::uint64_t limit_;
    std::uint64_t used_ = 0;
};

// One reservation per render, shared by the entry, worker and finalized files.
// Export can release the final owner on a different non-RT thread.
class M5DiskReservation final {
    struct Cleanup {
        std::uint64_t bytes = 0;
        M5CachePath path;
        std::shared_ptr<Cleanup> next;
    };
    struct ConstructionKey {};

  public:
    class Ledger {
      public:
        explicit Ledger(std::uint64_t bytes, M5MetadataAllocator<char> allocator = {}) noexcept
            : used_(bytes), reconciledRoots_(M5MetadataAllocator<CacheRoot>{allocator}) {}
        ~Ledger();
        std::uint64_t load() const noexcept { return used_.load(); }
        // Reconcile a dedicated derived-cache root before its first admission.
        // The ledger's metadata allocator owns the registry and all root leases.
        bool reconcile(const std::filesystem::path &root);

      private:
        friend class M5DiskReservation;
        void retryCleanup();
        void enqueueCleanup(std::shared_ptr<Cleanup>) noexcept;

        std::atomic<std::uint64_t> used_;
        std::mutex mutex_;
        std::shared_ptr<Cleanup> pending_;
        Cleanup *last_ = nullptr;
        std::mutex rootsMutex_;
        struct CacheRoot {
            M5CachePath path;
            int lockFd;
        };
        std::vector<CacheRoot, M5MetadataAllocator<CacheRoot>> reconciledRoots_;
    };

    static std::shared_ptr<const M5DiskReservation>
    acquire(const std::shared_ptr<Ledger> &ledger, std::uint64_t bytes, std::uint64_t limit,
            M5MetadataAllocator<char> allocator = {});
    M5DiskReservation(ConstructionKey, std::shared_ptr<Ledger> ledger,
                      std::shared_ptr<Cleanup> cleanup) noexcept
        : ledger_(std::move(ledger)), cleanup_(std::move(cleanup)) {}
    ~M5DiskReservation();
    M5DiskReservation(const M5DiskReservation &) = delete;
    M5DiskReservation &operator=(const M5DiskReservation &) = delete;

  private:
    friend class M5CacheDirectory;
    void deferCleanup(M5CachePath path) const noexcept;
    void releaseRemovedBytes(std::uint64_t bytes) const noexcept;

    std::shared_ptr<Ledger> ledger_;
    // Allocate the handoff node before work starts; cleanup failure cannot require an allocation.
    std::shared_ptr<Cleanup> cleanup_;
};

enum M5BundleStream : std::uint32_t {
    M5PcmStream = 1u << 0,
    M5ModulationStream = 1u << 1,
    M5HarmonicStream = 1u << 2,
    M5KeysWetStream = 1u << 3
};

struct M5CacheManifest {
    static constexpr std::uint32_t kVersion = 1;
    std::uint32_t version = kVersion;
    M5RenderIdentity identity{};
    std::uint32_t requiredStreams = 0;
    std::uint32_t completedStreams = 0;
    std::int64_t startSample = 0;
    std::int64_t endSample = 0;
    std::uint64_t pcmFrames = 0;
    std::uint64_t modulationFrames = 0;
    std::uint64_t harmonicFrames = 0;
};

// Non-RT transaction for one immutable cache bundle.  The temporary directory
// is the unit of publication: it is never discoverable as Ready and is renamed
// only after all streams and the authoritative manifest validate.
class M5CacheTransaction {
  public:
    M5CacheTransaction() = default;
    ~M5CacheTransaction();
    M5CacheTransaction(const M5CacheTransaction &) = delete;
    M5CacheTransaction &operator=(const M5CacheTransaction &) = delete;
    M5CacheTransaction(M5CacheTransaction &&) noexcept;
    M5CacheTransaction &operator=(M5CacheTransaction &&) noexcept;

    static M5CacheTransaction begin(const std::filesystem::path &root,
                                    const std::string &bundleName, const M5RenderIdentity &identity,
                                    std::uint32_t requiredStreams, M5Quota &quota,
                                    std::uint64_t reservationBytes, std::string *error = nullptr);
    bool valid() const noexcept { return valid_; }
    const std::filesystem::path &pcmPath() const noexcept { return pcmPath_; }
    const std::filesystem::path &modulationPath() const noexcept { return modulationPath_; }
    const std::filesystem::path &harmonicPath() const noexcept { return harmonicPath_; }
    const std::filesystem::path &finalPath() const noexcept { return finalPath_; }
    const M5RenderIdentity &identity() const noexcept { return identity_; }
    bool commit(std::string *error = nullptr);
    bool commitIfCurrent(const M5RenderIdentity &current, std::string *error = nullptr);
    void cancel() noexcept;
    bool committed() const noexcept { return committed_; }
    std::uint64_t reservationBytes() const noexcept { return reservationBytes_; }

    static bool readReady(const std::filesystem::path &bundlePath, const M5RenderIdentity &expected,
                          M5CacheManifest *manifest, std::string *error = nullptr);

  private:
    std::filesystem::path tempPath_;
    std::filesystem::path finalPath_;
    std::filesystem::path pcmPath_;
    std::filesystem::path modulationPath_;
    std::filesystem::path harmonicPath_;
    M5RenderIdentity identity_{};
    M5Quota *quota_ = nullptr;
    std::uint64_t reservationBytes_ = 0;
    std::uint32_t requiredStreams_ = 0;
    bool valid_ = false;
    bool committed_ = false;
    bool reservationReleased_ = false;
};

} // namespace dsp::m5
