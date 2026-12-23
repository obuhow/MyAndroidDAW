#pragma once

#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <type_traits>
#include <utility>

namespace dsp::m5 {

struct M5RenderBudget {
    static constexpr std::uint64_t kWorkerTemp = 128ull * 1024 * 1024;
    static constexpr std::uint64_t kResidentPcm = 64ull * 1024 * 1024;
    static constexpr std::uint64_t kResidentTimeline = 32ull * 1024 * 1024;
    static constexpr std::uint64_t kAggregate = 224ull * 1024 * 1024;
    static constexpr std::uint64_t kDiskCache = 1024ull * 1024 * 1024;
    std::uint64_t workerTemp = kWorkerTemp;
    std::uint64_t residentPcm = kResidentPcm;
    std::uint64_t residentTimeline = kResidentTimeline;
    std::uint64_t aggregate = kAggregate;
    std::uint64_t diskCache = kDiskCache;
};

template <class T> class M5MetadataAllocator;

// A single admission charges the worker, Live resources and independently pinned trace.
class M5MemoryReservation final {
    struct AllocationKey {};

  public:
    class Ledger {
      public:
        struct Usage {
            std::uint64_t worker = 0;
            std::uint64_t pcm = 0;
            std::uint64_t timeline = 0;
            // Aggregate-only charges: live bundle metadata plus backing
            // allocations made through M5MetadataAllocator.
            std::uint64_t metadata = 0;
            std::uint64_t aggregate = 0;
            std::uint64_t peakAggregate = 0;
        };
        [[nodiscard]] Usage usage() const noexcept;

      private:
        friend class M5MemoryReservation;
        template <class T> friend class M5MetadataAllocator;
        bool chargeMetadata(std::uint64_t bytes, std::uint64_t limit) noexcept;
        void releaseMetadata(std::uint64_t bytes) noexcept;
        mutable std::mutex mutex_;
        Usage usage_;
        std::uint64_t borrowedPcm_ = 0;
    };

    struct Admission {
        std::shared_ptr<const M5MemoryReservation> worker;
        std::shared_ptr<const M5MemoryReservation> resident;
        std::shared_ptr<const M5MemoryReservation> voiceDecisions;
    };
    static Admission acquire(const std::shared_ptr<Ledger> &ledger, const Ledger::Usage &requested,
                             const M5RenderBudget &limits, bool chargeOwners = false,
                             std::uint64_t voiceDecisionBytes = 0);
    static std::shared_ptr<M5MemoryReservation>
    borrowSource(const std::shared_ptr<Ledger> &, std::uint64_t bytes, const M5RenderBudget &);
    void setSourceOwned(bool owned) noexcept;
    M5MemoryReservation(AllocationKey, std::shared_ptr<Ledger> ledger, std::uint64_t aggregateLimit)
        : ledger_(std::move(ledger)), aggregateLimit_(aggregateLimit) {}
    ~M5MemoryReservation();
    M5MemoryReservation(const M5MemoryReservation &) = delete;
    M5MemoryReservation &operator=(const M5MemoryReservation &) = delete;
    [[nodiscard]] M5MetadataAllocator<char> metadataAllocator() const noexcept;
    [[nodiscard]] std::uint64_t reservedTimelineBytes() const noexcept { return charged_.timeline; }

  private:
    std::shared_ptr<Ledger> ledger_;
    std::uint64_t aggregateLimit_;
    Ledger::Usage charged_;
    std::uint64_t sourceBytes_ = 0;
    bool sourceOwned_ = false;
};

// Metadata outside PCM/pages and analysis indexes is charged to the aggregate.
// The allocator follows the allocation, without pinning the Live reservation.
template <class T> class M5MetadataAllocator {
  public:
    using value_type = T;
    using propagate_on_container_move_assignment = std::true_type;

    M5MetadataAllocator() noexcept = default;
    M5MetadataAllocator(std::shared_ptr<M5MemoryReservation::Ledger> ledger,
                        std::uint64_t limit) noexcept
        : ledger_(std::move(ledger)), limit_(limit) {}
    template <class U>
    M5MetadataAllocator(const M5MetadataAllocator<U> &other) noexcept
        : ledger_(other.ledger_), limit_(other.limit_) {}

    [[nodiscard]] T *allocate(std::size_t count) {
        if (count > std::numeric_limits<std::size_t>::max() / sizeof(T))
            throw std::bad_array_new_length{};
        const auto bytes = count * sizeof(T);
        if (ledger_ && !ledger_->chargeMetadata(bytes, limit_))
            throw std::bad_alloc{};
        try {
            return std::allocator<T>{}.allocate(count);
        } catch (...) {
            if (ledger_)
                ledger_->releaseMetadata(bytes);
            throw;
        }
    }

    void deallocate(T *pointer, std::size_t count) noexcept {
        std::allocator<T>{}.deallocate(pointer, count);
        if (ledger_)
            ledger_->releaseMetadata(count * sizeof(T));
    }

    template <class U> bool operator==(const M5MetadataAllocator<U> &other) const noexcept {
        return ledger_ == other.ledger_ && limit_ == other.limit_;
    }

    [[nodiscard]] bool accounted() const noexcept { return ledger_ != nullptr; }

  private:
    template <class U> friend class M5MetadataAllocator;
    std::shared_ptr<M5MemoryReservation::Ledger> ledger_;
    std::uint64_t limit_ = 0;
};

using M5CachePath = std::basic_string<char, std::char_traits<char>, M5MetadataAllocator<char>>;

} // namespace dsp::m5
