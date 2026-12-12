#include "dsp/m5/M5ControlProvider.h"

#include <algorithm>

namespace dsp::m5 {
namespace {

M5ControlStatus mapStatus(M5ReadStatus status) noexcept {
    switch (status) {
    case M5ReadStatus::Ready:
        return M5ControlStatus::Valid;
    case M5ReadStatus::Missing:
        return M5ControlStatus::Missing;
    case M5ReadStatus::Stale:
        return M5ControlStatus::Stale;
    case M5ReadStatus::Neutral:
        return M5ControlStatus::Neutral;
    case M5ReadStatus::Invalid:
        return M5ControlStatus::Corrupt;
    }
    return M5ControlStatus::Corrupt;
}

template <typename Frame> bool validStore(const M5TimelineStore &store) noexcept {
    return store.valid() && store.finalized() && store.frameCount() != 0 &&
           store.config().pageFrames != 0 &&
           store.config().pageFrames <= M5TimelineStore::kPageFrames;
}

} // namespace

M5ControlStatus InMemoryModulationProvider::lookupAtSample(std::int64_t sample,
                                                           ModulationFrame &out) const noexcept {
    out = ModulationFrame::neutral();
    if (timeline_ == nullptr || !timeline_->valid() || timeline_->revision() == 0)
        return M5ControlStatus::Missing;
    if (sample < timeline_->windowSize() || sample >= timeline_->sourceLength())
        return M5ControlStatus::Neutral;
    const auto index = static_cast<std::uint64_t>(sample - timeline_->windowSize()) /
                       static_cast<std::uint64_t>(timeline_->hopSize());
    return readFrameByIndex(index, out);
}

M5ControlStatus InMemoryModulationProvider::readFrameByIndex(std::uint64_t index,
                                                             ModulationFrame &out) const noexcept {
    out = ModulationFrame::neutral();
    if (timeline_ == nullptr || !timeline_->valid())
        return M5ControlStatus::Missing;
    if (index >= timeline_->frameCount())
        return M5ControlStatus::Neutral;
    out = timeline_->frame(static_cast<std::size_t>(index));
    return out.revision == timeline_->revision() ? M5ControlStatus::Valid : M5ControlStatus::Stale;
}

M5ControlStatus InMemoryHarmonicProvider::lookupAtSample(std::int64_t sample,
                                                         HarmonicContextFrame &out) const noexcept {
    out = {};
    if (timeline_ == nullptr || timeline_->config().revision == 0)
        return M5ControlStatus::Missing;
    const auto &cfg = timeline_->config();
    if (sample < cfg.sourceStart + HarmonicContextTimeline::kWindow ||
        sample >= cfg.sourceStart + cfg.sourceLength)
        return M5ControlStatus::Neutral;
    const auto index =
        static_cast<std::uint64_t>((sample - cfg.sourceStart - HarmonicContextTimeline::kWindow) /
                                   HarmonicContextTimeline::kHop);
    return readFrameByIndex(index, out);
}

M5ControlStatus
InMemoryHarmonicProvider::readFrameByIndex(std::uint64_t index,
                                           HarmonicContextFrame &out) const noexcept {
    out = {};
    if (timeline_ == nullptr || timeline_->config().revision == 0)
        return M5ControlStatus::Missing;
    if (index >= timeline_->frameCount())
        return M5ControlStatus::Neutral;
    const auto sample = timeline_->config().sourceStart + HarmonicContextTimeline::kWindow +
                        static_cast<std::int64_t>(index) * HarmonicContextTimeline::kHop;
    out = timeline_->read(sample, timeline_->config().revision);
    return out.revision == timeline_->config().revision ? M5ControlStatus::Valid
                                                        : M5ControlStatus::Stale;
}

M5ControlStatus PagedModulationProvider::load(std::uint64_t page,
                                              ModulationFrame &out) const noexcept {
    const auto pageSize = store_->config().pageFrames;
    for (std::size_t i = 0; i < loaded_.size(); ++i) {
        if (loaded_[i] && pageNumbers_[i] == page) {
            out = pages_[i][0];
            return M5ControlStatus::Valid;
        }
    }
    const auto slot = nextSlot_++ % loaded_.size();
    const auto first = page * pageSize;
    if (first >= store_->frameCount())
        return M5ControlStatus::Neutral;
    const auto count = std::min<std::uint64_t>(pageSize, store_->frameCount() - first);
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto status = store_->read(first + i, store_->revision(), &pages_[slot][i]);
        if (status != M5ReadStatus::Ready)
            return mapStatus(status);
    }
    loaded_[slot] = true;
    pageNumbers_[slot] = page;
    out = pages_[slot][0];
    return M5ControlStatus::Valid;
}

M5ControlStatus PagedModulationProvider::readFrameByIndex(std::uint64_t index,
                                                          ModulationFrame &out) const noexcept {
    out = ModulationFrame::neutral();
    if (store_ == nullptr || !validStore<ModulationFrame>(*store_))
        return M5ControlStatus::Missing;
    if (store_->revision() == 0)
        return M5ControlStatus::Stale;
    if (index >= store_->frameCount())
        return M5ControlStatus::Neutral;
    const auto page = index / store_->config().pageFrames;
    const auto offset = index % store_->config().pageFrames;
    for (std::size_t i = 0; i < loaded_.size(); ++i) {
        if (loaded_[i] && pageNumbers_[i] == page) {
            out = pages_[i][offset];
            return out.revision == store_->revision() ? M5ControlStatus::Valid
                                                      : M5ControlStatus::Stale;
        }
    }
    const auto slot = nextSlot_++ % loaded_.size();
    const auto first = page * store_->config().pageFrames;
    const auto count =
        std::min<std::uint64_t>(store_->config().pageFrames, store_->frameCount() - first);
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto status = store_->read(first + i, store_->revision(), &pages_[slot][i]);
        if (status != M5ReadStatus::Ready)
            return mapStatus(status);
    }
    loaded_[slot] = true;
    pageNumbers_[slot] = page;
    out = pages_[slot][offset];
    return out.revision == store_->revision() ? M5ControlStatus::Valid : M5ControlStatus::Stale;
}

M5ControlStatus PagedModulationProvider::lookupAtSample(std::int64_t sample,
                                                        ModulationFrame &out) const noexcept {
    out = ModulationFrame::neutral();
    if (store_ == nullptr || !validStore<ModulationFrame>(*store_))
        return M5ControlStatus::Missing;
    const auto &cfg = store_->config();
    const auto first = firstFrameSample();
    if (sample < first || sample >= sourceRange())
        return M5ControlStatus::Neutral;
    const auto index =
        static_cast<std::uint64_t>(sample - first) / static_cast<std::uint64_t>(cfg.hopSize);
    return readFrameByIndex(index, out);
}

M5ControlStatus PagedHarmonicProvider::load(std::uint64_t page,
                                            HarmonicContextFrame &out) const noexcept {
    const auto pageSize = store_->config().pageFrames;
    const auto slot = nextSlot_++ % loaded_.size();
    const auto first = page * pageSize;
    if (first >= store_->frameCount())
        return M5ControlStatus::Neutral;
    const auto count = std::min<std::uint64_t>(pageSize, store_->frameCount() - first);
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto status = store_->read(first + i, store_->revision(), &pages_[slot][i]);
        if (status != M5ReadStatus::Ready)
            return mapStatus(status);
    }
    loaded_[slot] = true;
    pageNumbers_[slot] = page;
    out = pages_[slot][0];
    return M5ControlStatus::Valid;
}

M5ControlStatus PagedHarmonicProvider::readFrameByIndex(std::uint64_t index,
                                                        HarmonicContextFrame &out) const noexcept {
    out = {};
    if (store_ == nullptr || !validStore<HarmonicContextFrame>(*store_))
        return M5ControlStatus::Missing;
    if (index >= store_->frameCount())
        return M5ControlStatus::Neutral;
    const auto page = index / store_->config().pageFrames;
    const auto offset = index % store_->config().pageFrames;
    for (std::size_t i = 0; i < loaded_.size(); ++i) {
        if (loaded_[i] && pageNumbers_[i] == page) {
            out = pages_[i][offset];
            return out.revision == store_->revision() ? M5ControlStatus::Valid
                                                      : M5ControlStatus::Stale;
        }
    }
    const auto slot = nextSlot_++ % loaded_.size();
    const auto first = page * store_->config().pageFrames;
    const auto count =
        std::min<std::uint64_t>(store_->config().pageFrames, store_->frameCount() - first);
    for (std::uint64_t i = 0; i < count; ++i) {
        const auto status = store_->read(first + i, store_->revision(), &pages_[slot][i]);
        if (status != M5ReadStatus::Ready)
            return mapStatus(status);
    }
    loaded_[slot] = true;
    pageNumbers_[slot] = page;
    out = pages_[slot][offset];
    return out.revision == store_->revision() ? M5ControlStatus::Valid : M5ControlStatus::Stale;
}

M5ControlStatus PagedHarmonicProvider::lookupAtSample(std::int64_t sample,
                                                      HarmonicContextFrame &out) const noexcept {
    out = {};
    if (store_ == nullptr || !validStore<HarmonicContextFrame>(*store_))
        return M5ControlStatus::Missing;
    const auto &cfg = store_->config();
    const auto first = firstFrameSample();
    if (sample < first || sample >= sourceRange())
        return M5ControlStatus::Neutral;
    const auto index =
        static_cast<std::uint64_t>(sample - first) / static_cast<std::uint64_t>(cfg.hopSize);
    return readFrameByIndex(index, out);
}

namespace {
M5ControlStatus residentStatus(M5ReadStatus status) noexcept {
    switch (status) {
    case M5ReadStatus::Ready:
        return M5ControlStatus::Valid;
    case M5ReadStatus::Neutral:
        return M5ControlStatus::Neutral;
    case M5ReadStatus::Stale:
        return M5ControlStatus::Stale;
    case M5ReadStatus::Missing:
        return M5ControlStatus::Missing;
    case M5ReadStatus::Invalid:
        return M5ControlStatus::Corrupt;
    }
    return M5ControlStatus::Corrupt;
}
} // namespace

M5ControlStatus M5ResidentModulationProvider::lookupAtSample(std::int64_t sample,
                                                             ModulationFrame &out) const noexcept {
    return residentStatus(reader_.readAtSample(sample, revision_, &out));
}

M5ControlStatus
M5ResidentModulationProvider::readFrameByIndex(std::uint64_t index,
                                               ModulationFrame &out) const noexcept {
    return residentStatus(reader_.read(index, revision_, &out));
}

M5ControlStatus
M5ResidentHarmonicProvider::lookupAtSample(std::int64_t sample,
                                           HarmonicContextFrame &out) const noexcept {
    return residentStatus(reader_.readAtSample(sample, revision_, &out));
}

M5ControlStatus
M5ResidentHarmonicProvider::readFrameByIndex(std::uint64_t index,
                                             HarmonicContextFrame &out) const noexcept {
    return residentStatus(reader_.read(index, revision_, &out));
}

} // namespace dsp::m5
