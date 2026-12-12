#include "dsp/m5/M5RenderWorker.h"

namespace dsp::m5 {

M5RenderWorker::M5RenderWorker(std::size_t completionCapacity)
    : completionCapacity_(completionCapacity == 0 ? 1 : completionCapacity),
      thread_(&M5RenderWorker::run, this) {}

M5RenderWorker::~M5RenderWorker() { stop(); }

bool M5RenderWorker::submit(M5RenderWorkRequest request, RenderFunction render) {
    if (!request.identity.valid() || request.requestGeneration == 0 || !render)
        return false;
    std::lock_guard lock(mutex_);
    if (stopping_ || pending_.size() >= 1)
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
            pushStopped(it->request);
            pending_.erase(it);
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
    if (stopped_.empty())
        return false;
    stopped = stopped_.front();
    stopped_.pop_front();
    return true;
}

bool M5RenderWorker::waitForStart(const M5RenderIdentity &identity, std::uint64_t generation) {
    std::unique_lock lock(mutex_);
    startedCondition_.wait(lock, [&] {
        return (active_ && activeIdentity_ == identity && activeGeneration_ == generation) ||
               stopping_;
    });
    return active_ && activeIdentity_ == identity && activeGeneration_ == generation;
}

void M5RenderWorker::stop() noexcept {
    {
        std::lock_guard lock(mutex_);
        if (stopping_)
            return;
        stopping_ = true;
        cancelActive_.store(true, std::memory_order_release);
        while (!pending_.empty()) {
            pushStopped(pending_.front().request);
            pending_.pop_front();
        }
    }
    condition_.notify_one();
    startedCondition_.notify_all();
    if (thread_.joinable())
        thread_.join();
}

bool M5RenderWorker::running() const noexcept {
    std::lock_guard lock(mutex_);
    return !stopping_;
}

void M5RenderWorker::pushStopped(const M5RenderWorkRequest &request) {
    stopped_.push_back(StoppedWork{request.identity, request.requestGeneration});
}

void M5RenderWorker::run() {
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
            startedCondition_.notify_all();
        }

        CompletionSink sink = [&](M5StreamCompletion completion) {
            std::lock_guard lock(mutex_);
            if (completions_.size() < completionCapacity_)
                completions_.push_back(std::move(completion));
        };
        item.render(item.request, cancelActive_, std::move(sink));

        {
            std::lock_guard lock(mutex_);
            pushStopped(item.request);
            active_ = false;
            activeIdentity_ = {};
            activeGeneration_ = 0;
            startedCondition_.notify_all();
        }
    }
}

} // namespace dsp::m5
