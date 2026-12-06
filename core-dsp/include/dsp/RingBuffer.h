#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace dsp {

// A bounded, single-producer/single-consumer queue. The producer owns write()
// and push(); the consumer owns read() and pop(). availableToWrite() is intended
// for the producer, and availableToRead() for the consumer. reset() requires
// both sides to be stopped.
template <typename T> class SpscRingBuffer final {
    static_assert(std::atomic<std::size_t>::is_always_lock_free,
                  "SpscRingBuffer requires lock-free size_t atomics");
    static_assert(std::is_nothrow_copy_assignable_v<T>,
                  "SpscRingBuffer requires nothrow copy-assignable elements");

  public:
    explicit SpscRingBuffer(std::size_t requestedCapacity)
        : capacity_(roundUpCapacity(requestedCapacity)), mask_(capacity_ - 1), storage_(capacity_) {
    }

    SpscRingBuffer(const SpscRingBuffer &) = delete;
    SpscRingBuffer &operator=(const SpscRingBuffer &) = delete;
    SpscRingBuffer(SpscRingBuffer &&) = delete;
    SpscRingBuffer &operator=(SpscRingBuffer &&) = delete;

    // Writes as many elements as fit. No allocation or blocking occurs here.
    [[nodiscard]] std::size_t write(const T *data, std::size_t count) noexcept {
        if (data == nullptr || count == 0) {
            return 0;
        }

        const std::size_t writeIndex = writeIndex_.load(std::memory_order_relaxed);
        const std::size_t readIndex = readIndex_.load(std::memory_order_acquire);
        const std::size_t used = writeIndex - readIndex;
        const std::size_t writable = capacity_ - used;
        const std::size_t countToWrite = std::min(count, writable);
        if (countToWrite == 0) {
            return 0;
        }

        const std::size_t offset = writeIndex & mask_;
        const std::size_t firstCount = std::min(countToWrite, capacity_ - offset);
        std::copy_n(data, firstCount, storage_.data() + offset);
        const std::size_t secondCount = countToWrite - firstCount;
        if (secondCount != 0) {
            std::copy_n(data + firstCount, secondCount, storage_.data());
        }

        writeIndex_.store(writeIndex + countToWrite, std::memory_order_release);
        return countToWrite;
    }

    // Overwrite variant: when the buffer is full, the oldest samples are discarded so
    // that the freshest signal is always retained. Returns the number of elements stored.
    [[nodiscard]] std::size_t writeOverwrite(const T *data, std::size_t count) noexcept {
        std::size_t dropped = 0;
        return writeOverwrite(data, count, dropped);
    }

    [[nodiscard]] std::size_t writeOverwrite(const T *data, std::size_t count,
                                             std::size_t &dropped) noexcept {
        dropped = 0;
        if (data == nullptr || count == 0) {
            return 0;
        }

        std::size_t writeIndex = writeIndex_.load(std::memory_order_relaxed);
        std::size_t readIndex = readIndex_.load(std::memory_order_acquire);
        std::size_t used = writeIndex - readIndex;

        const T *src = data;
        std::size_t toWrite = count;
        if (toWrite > capacity_) {
            const std::size_t skip = toWrite - capacity_;
            src += skip;
            toWrite = capacity_;
            dropped += skip + used;
            readIndex = writeIndex;
            used = 0;
        }

        if (toWrite > capacity_ - used) {
            const std::size_t drop = toWrite - (capacity_ - used);
            readIndex += drop;
            used -= drop;
            dropped += drop;
        }

        const std::size_t offset = writeIndex & mask_;
        const std::size_t firstCount = std::min(toWrite, capacity_ - offset);
        std::copy_n(src, firstCount, storage_.data() + offset);
        const std::size_t secondCount = toWrite - firstCount;
        if (secondCount != 0) {
            std::copy_n(src + firstCount, secondCount, storage_.data());
        }

        writeIndex += toWrite;
        writeIndex_.store(writeIndex, std::memory_order_release);
        readIndex_.store(readIndex, std::memory_order_release);
        return toWrite;
    }

    // Alias kept for callers that prefer the "latest" wording.
    [[nodiscard]] std::size_t writeLatest(const T *data, std::size_t count) noexcept {
        return writeOverwrite(data, count);
    }
    [[nodiscard]] std::size_t writeLatest(const T *data, std::size_t count,
                                          std::size_t &dropped) noexcept {
        return writeOverwrite(data, count, dropped);
    }

    // Reads as many available elements as requested. No allocation or blocking occurs here.
    [[nodiscard]] std::size_t read(T *destination, std::size_t count) noexcept {
        if (destination == nullptr || count == 0) {
            return 0;
        }

        const std::size_t readIndex = readIndex_.load(std::memory_order_relaxed);
        const std::size_t writeIndex = writeIndex_.load(std::memory_order_acquire);
        const std::size_t readable = writeIndex - readIndex;
        const std::size_t countToRead = std::min(count, readable);
        if (countToRead == 0) {
            return 0;
        }

        const std::size_t offset = readIndex & mask_;
        const std::size_t firstCount = std::min(countToRead, capacity_ - offset);
        std::copy_n(storage_.data() + offset, firstCount, destination);
        const std::size_t secondCount = countToRead - firstCount;
        if (secondCount != 0) {
            std::copy_n(storage_.data(), secondCount, destination + firstCount);
        }

        readIndex_.store(readIndex + countToRead, std::memory_order_release);
        return countToRead;
    }

    [[nodiscard]] bool push(const T &item) noexcept {
        const std::size_t writeIndex = writeIndex_.load(std::memory_order_relaxed);
        const std::size_t readIndex = readIndex_.load(std::memory_order_acquire);
        if (writeIndex - readIndex >= capacity_) {
            return false;
        }

        storage_[writeIndex & mask_] = item;
        writeIndex_.store(writeIndex + 1, std::memory_order_release);
        return true;
    }

    [[nodiscard]] bool pop(T &item) noexcept {
        const std::size_t readIndex = readIndex_.load(std::memory_order_relaxed);
        const std::size_t writeIndex = writeIndex_.load(std::memory_order_acquire);
        if (readIndex == writeIndex) {
            return false;
        }

        item = storage_[readIndex & mask_];
        readIndex_.store(readIndex + 1, std::memory_order_release);
        return true;
    }

    [[nodiscard]] std::size_t availableToRead() const noexcept {
        const std::size_t writeIndex = writeIndex_.load(std::memory_order_acquire);
        const std::size_t readIndex = readIndex_.load(std::memory_order_relaxed);
        return writeIndex - readIndex;
    }

    [[nodiscard]] std::size_t availableToWrite() const noexcept {
        const std::size_t writeIndex = writeIndex_.load(std::memory_order_relaxed);
        const std::size_t readIndex = readIndex_.load(std::memory_order_acquire);
        return capacity_ - (writeIndex - readIndex);
    }

    void clear() noexcept { reset(); }

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

    // Only call after the producer and consumer have both stopped.
    void reset() noexcept {
        writeIndex_.store(0, std::memory_order_relaxed);
        readIndex_.store(0, std::memory_order_relaxed);
    }

  private:
    static std::size_t roundUpCapacity(std::size_t requestedCapacity) {
        if (requestedCapacity == 0) {
            throw std::invalid_argument("SpscRingBuffer capacity must be greater than zero");
        }

        constexpr std::size_t kMaximumCapacity = std::numeric_limits<std::size_t>::max() / 2 + 1;
        if (requestedCapacity > kMaximumCapacity) {
            throw std::length_error("SpscRingBuffer capacity is too large");
        }

        std::size_t rounded = 1;
        while (rounded < requestedCapacity) {
            rounded <<= 1U;
        }
        return rounded;
    }

    const std::size_t capacity_;
    const std::size_t mask_;
    std::vector<T> storage_;

    alignas(64) std::atomic<std::size_t> writeIndex_{0};
    alignas(64) std::atomic<std::size_t> readIndex_{0};
};

} // namespace dsp
