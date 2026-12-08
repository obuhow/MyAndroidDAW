#include "dsp/RingBuffer.h"
#include "dsp/LatestPublication.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <stdexcept>
#include <thread>

#include <gtest/gtest.h>

namespace {

TEST(LatestPublicationTest, SlowReaderKeepsWholeFramesAndCatchesUpToLatest) {
    struct Frame {
        std::array<unsigned, 8192> pcm{};
        unsigned stamp = 0;
    };
    dsp::LatestPublication<Frame> publication;
    std::atomic<bool> readerOwnsFrame{false};
    std::atomic<bool> done{false};
    std::thread producer([&] {
        for (unsigned stamp = 1; stamp <= 2048; ++stamp) {
            auto &frame = publication.writable();
            frame.stamp = stamp;
            frame.pcm.fill(stamp);
            const bool replaced = publication.publish();
            if (stamp == 1) {
                while (!readerOwnsFrame.load())
                    std::this_thread::yield();
            } else {
                EXPECT_EQ(replaced, stamp > 2);
            }
        }
        done.store(true);
    });
    const Frame *first = nullptr;
    while ((first = publication.acquire()) == nullptr)
        std::this_thread::yield();
    readerOwnsFrame.store(true);
    do {
        EXPECT_EQ(first->stamp, 1U);
        EXPECT_TRUE(std::all_of(first->pcm.begin(), first->pcm.end(),
                                [](auto value) { return value == 1U; }));
    } while (!done.load());
    producer.join();
    const auto *latest = publication.acquire();
    ASSERT_NE(latest, nullptr);
    EXPECT_EQ(latest->stamp, 2048U);
    EXPECT_TRUE(std::all_of(latest->pcm.begin(), latest->pcm.end(),
                            [&](auto value) { return value == latest->stamp; }));
}

TEST(SpscRingBufferTest, PushPopPreserveFifoOrderAndAvailability) {
    dsp::SpscRingBuffer<float> buffer(4);

    EXPECT_EQ(buffer.capacity(), 4U);
    EXPECT_EQ(buffer.availableToRead(), 0U);
    EXPECT_EQ(buffer.availableToWrite(), 4U);

    EXPECT_TRUE(buffer.push(0.25F));
    EXPECT_TRUE(buffer.push(-0.5F));
    EXPECT_EQ(buffer.availableToRead(), 2U);
    EXPECT_EQ(buffer.availableToWrite(), 2U);

    float value = 0.0F;
    EXPECT_TRUE(buffer.pop(value));
    EXPECT_FLOAT_EQ(value, 0.25F);
    EXPECT_TRUE(buffer.pop(value));
    EXPECT_FLOAT_EQ(value, -0.5F);
    EXPECT_EQ(buffer.availableToRead(), 0U);
    EXPECT_EQ(buffer.availableToWrite(), 4U);
}

TEST(SpscRingBufferTest, EmptyReadAndFullWriteDoNotChangeQueuedData) {
    dsp::SpscRingBuffer<int> buffer(2);
    int value = -1;
    const std::array<int, 3> input{10, 20, 30};

    EXPECT_EQ(buffer.read(&value, 1), 0U);
    EXPECT_FALSE(buffer.pop(value));
    EXPECT_EQ(buffer.write(input.data(), input.size()), 2U);
    EXPECT_EQ(buffer.availableToRead(), 2U);
    EXPECT_EQ(buffer.availableToWrite(), 0U);
    EXPECT_FALSE(buffer.push(30));
    EXPECT_EQ(buffer.write(input.data() + 2, 1), 0U);

    EXPECT_TRUE(buffer.pop(value));
    EXPECT_EQ(value, 10);
    EXPECT_TRUE(buffer.pop(value));
    EXPECT_EQ(value, 20);
    EXPECT_FALSE(buffer.pop(value));
}

TEST(SpscRingBufferTest, BatchReadWriteWrapAroundAcrossMultipleCycles) {
    // The requested capacity rounds up to eight; every cycle crosses its end.
    dsp::SpscRingBuffer<int> buffer(5);
    ASSERT_EQ(buffer.capacity(), 8U);

    std::array<int, 5> first{};
    std::array<int, 5> second{};
    std::array<int, 4> firstRead{};
    std::array<int, 6> secondRead{};

    for (int cycle = 0; cycle < 40; ++cycle) {
        for (int i = 0; i < 5; ++i) {
            first[static_cast<std::size_t>(i)] = cycle * 10 + i;
            second[static_cast<std::size_t>(i)] = cycle * 10 + 5 + i;
        }

        ASSERT_EQ(buffer.write(first.data(), first.size()), first.size());
        ASSERT_EQ(buffer.read(firstRead.data(), firstRead.size()), firstRead.size());
        for (int i = 0; i < 4; ++i) {
            EXPECT_EQ(firstRead[static_cast<std::size_t>(i)], cycle * 10 + i);
        }

        // One item remains, so these five writes span the backing array boundary.
        ASSERT_EQ(buffer.write(second.data(), second.size()), second.size());
        ASSERT_EQ(buffer.read(secondRead.data(), secondRead.size()), secondRead.size());
        EXPECT_EQ(secondRead[0], cycle * 10 + 4);
        for (int i = 0; i < 5; ++i) {
            EXPECT_EQ(secondRead[static_cast<std::size_t>(i + 1)], cycle * 10 + 5 + i);
        }
        EXPECT_EQ(buffer.availableToRead(), 0U);
    }
}

TEST(SpscRingBufferTest, RoundsCapacityToPowerOfTwoAndCanResetWhenStopped) {
    dsp::SpscRingBuffer<int> buffer(9);
    EXPECT_EQ(buffer.capacity(), 16U);
    EXPECT_TRUE(buffer.push(42));

    buffer.reset();

    EXPECT_EQ(buffer.availableToRead(), 0U);
    EXPECT_EQ(buffer.availableToWrite(), 16U);
    int value = 0;
    EXPECT_FALSE(buffer.pop(value));
}

TEST(SpscRingBufferTest, RejectsZeroCapacity) {
    EXPECT_THROW((dsp::SpscRingBuffer<int>(0)), std::invalid_argument);
}

TEST(SpscRingBufferTest, TransfersOneMillionSamplesBetweenTwoThreadsWithoutLoss) {
    constexpr std::size_t kSampleCount = 1'000'000;
    constexpr std::size_t kProducerChunkSize = 37;
    constexpr std::size_t kConsumerChunkSize = 53;

    dsp::SpscRingBuffer<float> buffer(1024);
    std::atomic<bool> abort{false};
    std::atomic<bool> dataIntact{true};
    std::size_t produced = 0;
    std::size_t consumed = 0;

    std::thread producer([&] {
        std::array<float, kProducerChunkSize> chunk{};
        std::size_t batch = 0;
        while (produced < kSampleCount && !abort.load(std::memory_order_relaxed)) {
            const std::size_t count =
                std::min(1U + (batch * 17U) % kProducerChunkSize, kSampleCount - produced);
            for (std::size_t i = 0; i < count; ++i) {
                chunk[i] = static_cast<float>(produced + i);
            }

            std::size_t offset = 0;
            while (offset < count && !abort.load(std::memory_order_relaxed)) {
                const std::size_t written = buffer.write(chunk.data() + offset, count - offset);
                offset += written;
                if (written == 0) {
                    std::this_thread::yield();
                }
            }
            if (offset != count) {
                break;
            }
            produced += count;
            ++batch;
        }
    });

    std::thread consumer([&] {
        std::array<float, kConsumerChunkSize> chunk{};
        std::size_t batch = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);

        while (consumed < kSampleCount && !abort.load(std::memory_order_relaxed)) {
            if (std::chrono::steady_clock::now() >= deadline) {
                dataIntact.store(false, std::memory_order_relaxed);
                abort.store(true, std::memory_order_relaxed);
                break;
            }

            const std::size_t requested =
                std::min(1U + (batch * 13U) % kConsumerChunkSize, kSampleCount - consumed);
            const std::size_t read = buffer.read(chunk.data(), requested);
            if (read == 0) {
                std::this_thread::yield();
                continue;
            }

            for (std::size_t i = 0; i < read; ++i) {
                if (chunk[i] != static_cast<float>(consumed + i)) {
                    dataIntact.store(false, std::memory_order_relaxed);
                }
            }
            consumed += read;
            ++batch;
        }
    });

    producer.join();
    consumer.join();

    EXPECT_FALSE(abort.load(std::memory_order_relaxed));
    EXPECT_TRUE(dataIntact.load(std::memory_order_relaxed));
    EXPECT_EQ(produced, kSampleCount);
    EXPECT_EQ(consumed, kSampleCount);
    EXPECT_EQ(buffer.availableToRead(), 0U);
}

} // namespace

TEST(SpscRingBufferTest, PublishesSignalBlockForAnalysis) {
    dsp::SpscRingBuffer<float> buffer(1 << 12);
    std::vector<float> block(256, 0.5f);
    ASSERT_EQ(buffer.write(block.data(), block.size()), block.size());
    std::vector<float> out(block.size(), 0.0f);
    ASSERT_EQ(buffer.read(out.data(), out.size()), out.size());
    for (float v : out) {
        EXPECT_FLOAT_EQ(v, 0.5f);
    }
}

TEST(SpscRingBufferTest, ResetClearsPreviouslyWrittenData) {
    dsp::SpscRingBuffer<int> buffer(8);
    const std::array<int, 3> input{1, 2, 3};
    ASSERT_EQ(buffer.write(input.data(), input.size()), input.size());

    buffer.reset();

    std::array<int, 3> output{};
    EXPECT_EQ(buffer.read(output.data(), output.size()), 0U);
    EXPECT_EQ(buffer.availableToRead(), 0U);
}
