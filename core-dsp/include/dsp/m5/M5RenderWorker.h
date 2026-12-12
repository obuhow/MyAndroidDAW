#pragma once

#include "dsp/m5/M5RenderBundle.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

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

struct M5RenderWorkRequest {
    M5RenderIdentity identity{};
    std::uint64_t requestGeneration = 0;
    std::uint32_t requiredStreams = 0;
    std::int64_t startSample = 0;
    std::int64_t endSample = 0;
    std::int32_t sampleRate = 0;
    // The snapshot pins source PCM until the worker has stopped and the
    // coordinator has released the request.
    std::shared_ptr<const std::vector<float>> sourcePcm;
    M5RenderBudget budget{};
    // Optional aligned stereo roles. sourcePcm is Bass and supplies omitted roles.
    std::shared_ptr<const std::vector<float>> vocalPcm{};
    std::shared_ptr<const std::vector<float>> keysPcm{};
};

class M5RenderWorker {
  public:
    using CompletionSink = std::function<void(M5StreamCompletion)>;
    using RenderFunction =
        std::function<void(const M5RenderWorkRequest &, const std::atomic_bool &, CompletionSink)>;

    struct StoppedWork {
        M5RenderIdentity identity{};
        std::uint64_t requestGeneration = 0;
    };

    explicit M5RenderWorker(std::size_t completionCapacity = 32);
    ~M5RenderWorker();
    M5RenderWorker(const M5RenderWorker &) = delete;
    M5RenderWorker &operator=(const M5RenderWorker &) = delete;

    bool submit(M5RenderWorkRequest request, RenderFunction render);
    bool cancel(const M5RenderIdentity &identity, std::uint64_t generation) noexcept;
    bool pollCompletion(M5StreamCompletion &completion);
    bool pollStopped(StoppedWork &stopped);
    bool waitForStart(const M5RenderIdentity &identity, std::uint64_t generation);
    void stop() noexcept;
    bool running() const noexcept;

  private:
    struct WorkItem {
        M5RenderWorkRequest request;
        RenderFunction render;
    };
    void run();
    void pushStopped(const M5RenderWorkRequest &request);

    const std::size_t completionCapacity_;
    mutable std::mutex mutex_;
    std::condition_variable condition_;
    std::condition_variable startedCondition_;
    std::deque<WorkItem> pending_;
    std::deque<M5StreamCompletion> completions_;
    std::deque<StoppedWork> stopped_;
    std::atomic_bool cancelActive_{false};
    bool stopping_ = false;
    bool active_ = false;
    M5RenderIdentity activeIdentity_{};
    std::uint64_t activeGeneration_ = 0;
    std::thread thread_;
};

} // namespace dsp::m5
