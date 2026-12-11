#include "dsp/m5/M5TimelineBuilder.h"

#include <array>

namespace dsp::m5 {
bool M5TimelineBuilder::buildModulation(M5TimelineStore &store, std::uint64_t count,
                                        const ModulationProducer &producer, std::string *error) {
    if (!producer || !store.valid()) {
        if (error)
            *error = "invalid builder";
        return false;
    }
    std::array<ModulationFrame, M5TimelineStore::kPageFrames> page{};
    for (std::uint64_t base = 0; base < count; base += page.size()) {
        const auto size =
            static_cast<std::size_t>(std::min<std::uint64_t>(page.size(), count - base));
        for (std::size_t i = 0; i < size; ++i) {
            if (!producer(base + i, page[i]))
                return false;
        }
        if (!store.append(std::span<const ModulationFrame>(page.data(), size), error))
            return false;
    }
    return store.finalize(error);
}
bool M5TimelineBuilder::buildHarmonic(M5TimelineStore &store, std::uint64_t count,
                                      const HarmonicProducer &producer, std::string *error) {
    if (!producer || !store.valid()) {
        if (error)
            *error = "invalid builder";
        return false;
    }
    std::array<HarmonicContextFrame, M5TimelineStore::kPageFrames> page{};
    for (std::uint64_t base = 0; base < count; base += page.size()) {
        const auto size =
            static_cast<std::size_t>(std::min<std::uint64_t>(page.size(), count - base));
        for (std::size_t i = 0; i < size; ++i) {
            if (!producer(base + i, page[i]))
                return false;
        }
        if (!store.append(std::span<const HarmonicContextFrame>(page.data(), size), error))
            return false;
    }
    return store.finalize(error);
}
} // namespace dsp::m5
