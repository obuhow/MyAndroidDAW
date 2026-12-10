#pragma once

#include "dsp/m5/M5Control.h"

namespace dsp::m5 {

struct HarmonicContextFrame {
    static constexpr std::size_t kMaxNotes = 8;
    static constexpr auto ValidActiveNotes = ModulationFrame::ValidActiveNotes;
    static constexpr auto ValidBass = ModulationFrame::ValidBass;
    static constexpr auto ValidKey = ModulationFrame::ValidKey;

    std::int64_t frameIndex = 0;
    std::uint64_t revision = 0;
    std::array<ActiveNote, kMaxNotes> activeNotes{};
    std::int32_t bassMidiNote = -1;
    std::uint32_t validFlags = 0;
    std::uint8_t activeNoteCount = 0;
    std::uint8_t keyRoot = 0;
    Scale scale = Scale::Unknown;
};

static_assert(std::is_trivially_copyable_v<HarmonicContextFrame>);
static_assert(std::is_standard_layout_v<HarmonicContextFrame>);

} // namespace dsp::m5
