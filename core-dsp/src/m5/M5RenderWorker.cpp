#include "dsp/m5/M5RenderWorker.h"

#include "M5PreparationMemoryScope.h"

#include <algorithm>

namespace dsp::m5 {

M5RenderWorker::M5RenderWorker(std::size_t completionCapacity, M5MetadataAllocator<char> allocator)
    : completionCapacity_(std::clamp(completionCapacity, std::size_t{1}, kStoppedCapacity)),
      pending_(allocator), completions_(allocator), thread_(&M5RenderWorker::run, this) {}

M5RenderWorker::~M5RenderWorker() { stop(); }

bool M5RenderWorker::submit(M5RenderWorkRequest request, RenderFunction render) {
    if (!request.identity.valid() || request.requestGeneration == 0 || !render)
        return false;
    std::lock_guard lock(mutex_);
    if (stopping_ || !pending_.empty() || stoppedCount_ + active_ >= kStoppedCapacity)
        return false;
    pending_.push_back(WorkItem{std::move(request), std::move(render)});
    condition_.notify_one();
    return true;
}

bool M5RenderWorker::cancel(const M5RenderIdentity &identity, std::uint64_t generation) noexcept {
    std::lock_guard lock(mutex_);
    if (active_ && activeIdentity_ == identity && activeGeneration_ == generation) {
        cancelActive_.store(true, std::memory_order_release);
        return true;
    }
    for (auto it = pending_.begin(); it != pending_.end(); ++it) {
        if (it->request.identity == identity && it->request.requestGeneration == generation) {
            const StoppedWork stopped{it->request.identity, it->request.requestGeneration};
            pending_.erase(it);
            pushStopped(stopped);
            return true;
        }
    }
    return false;
}

bool M5RenderWorker::pollCompletion(M5StreamCompletion &completion) {
    std::lock_guard lock(mutex_);
    if (completions_.empty())
        return false;
    completion = std::move(completions_.front());
    completions_.pop_front();
    return true;
}

bool M5RenderWorker::pollStopped(StoppedWork &stopped) {
    std::lock_guard lock(mutex_);
    if (stoppedCount_ == 0)
        return false;
    stopped = stopped_[stoppedHead_];
    stoppedHead_ = (stoppedHead_ + 1) % kStoppedCapacity;
    --stoppedCount_;
    return true;
}

bool M5RenderWorker::takeEvents(Events &events) noexcept {
    const std::lock_guard lock(mutex_);
    events.completionCount = completions_.size();
    for (std::size_t i = 0; i < events.completionCount; ++i) {
        events.completions[i] = std::move(completions_.front());
        completions_.pop_front();
    }
    events.stoppedCount = stoppedCount_;
    for (std::size_t i = 0; i < stoppedCount_; ++i)
        events.stopped[i] = stopped_[(stoppedHead_ + i) % kStoppedCapacity];
    stoppedHead_ = 0;
    stoppedCount_ = 0;
    return !active_ && pending_.empty();
}

bool M5RenderWorker::waitForStart(const M5RenderIdentity &identity, std::uint64_t generation) {
    std::unique_lock lock(mutex_);
    stateCondition_.wait(lock, [&] {
        return stopping_ || pending_.empty() ||
               (active_ && activeIdentity_ == identity && activeGeneration_ == generation);
    });
    return active_ && activeIdentity_ == identity && activeGeneration_ == generation;
}

bool M5RenderWorker::waitForStoppedForTest(const M5RenderIdentity &identity,
                                           std::uint64_t generation) {
    std::unique_lock lock(mutex_);
    bool stopped = false;
    stateCondition_.wait(lock, [&] {
        for (std::size_t i = 0; i < stoppedCount_; ++i) {
            const auto &item = stopped_[(stoppedHead_ + i) % kStoppedCapacity];
            if (item.identity == identity && item.requestGeneration == generation) {
                stopped = true;
                return true;
            }
        }
        const bool active =
            active_ && activeIdentity_ == identity && activeGeneration_ == generation;
        const bool pending = !pending_.empty() && pending_.front().request.identity == identity &&
                             pending_.front().request.requestGeneration == generation;
        return !active && !pending;
    });
    return stopped;
}

void M5RenderWorker::stop() noexcept {
    {
        std::lock_guard lock(mutex_);
        if (stopping_)
            return;
        stopping_ = true;
        cancelActive_.store(true, std::memory_order_release);
        while (!pending_.empty()) {
            const auto &request = pending_.front().request;
            const StoppedWork stopped{request.identity, request.requestGeneration};
            pending_.pop_front();
            pushStopped(stopped);
        }
    }
    condition_.notify_one();
    stateCondition_.notify_all();
    if (thread_.joinable())
        thread_.join();
}

bool M5RenderWorker::running() const noexcept {
    std::lock_guard lock(mutex_);
    return !stopping_;
}

void M5RenderWorker::pushStopped(StoppedWork stopped) noexcept {
    stopped_[(stoppedHead_ + stoppedCount_) % kStoppedCapacity] = stopped;
    ++stoppedCount_;
    stateCondition_.notify_all();
}

void M5RenderWorker::run() {
    M5_PREPARATION_MEMORY(WorkerQueue);
    for (;;) {
        WorkItem item;
        {
            std::unique_lock lock(mutex_);
            condition_.wait(lock, [&] { return stopping_ || !pending_.empty(); });
            if (stopping_ && pending_.empty())
                return;
            item = std::move(pending_.front());
            pending_.pop_front();
            active_ = true;
            activeIdentity_ = item.request.identity;
            activeGeneration_ = item.request.requestGeneration;
            cancelActive_.store(false, std::memory_order_release);
            stateCondition_.notify_all();
        }

        try {
            CompletionSink sink = [&](M5StreamCompletion completion) {
                if (completion.resource)
                    completion.resource->memoryReservation_ = item.request.memoryReservation;
                M5_PREPARATION_MEMORY(WorkerQueue);
                std::lock_guard lock(mutex_);
                if (completions_.size() < completionCapacity_)
                    completions_.push_back(std::move(completion));
            };
            item.render(item.request, cancelActive_, std::move(sink));
        } catch (...) {
            // The coordinator fails incomplete work when it consumes the barrier.
        }
        const StoppedWork stopped{item.request.identity, item.request.requestGeneration};
        item = {};

        {
            std::lock_guard lock(mutex_);
            active_ = false;
            activeIdentity_ = {};
            activeGeneration_ = 0;
            pushStopped(stopped);
        }
    }
}

} // namespace dsp::m5
