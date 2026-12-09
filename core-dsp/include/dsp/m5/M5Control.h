#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace dsp::m5 {

enum class Scale : std::uint8_t { Unknown = 0, Major = 1, Minor = 2 };

struct ActiveNote {
    std::int32_t midiNote = -1;
    float confidence = 0.0f;
    std::int64_t startSample = 0;
    std::int64_t endSample = 0;
};

struct ModulationFrame {
    std::int64_t frameIndex = 0;
    std::uint64_t revision = 0;

    float freqHz = 0.0f;
    std::int32_t midiNote = -1;
    float centsDeviation = 0.0f;
    float pitchConfidence = 0.0f;
    bool voiced = false;

    float vocalEnvelope = 0.0f;
    float vocalRmsDb = -120.0f;

    float spectralCentroidHz = 0.0f;
    float spectralFlatness = 0.0f;
    float hnrDb = 0.0f;

    float vibratoRateHz = 0.0f;
    float bpm = 120.0f;
    float beatPhase = 0.0f;

    std::int32_t bassMidiNote = -1;

    std::array<ActiveNote, 8> activeNotes{};
    std::uint8_t activeNoteCount = 0;

    std::uint8_t keyRoot = 0;
    Scale scale = Scale::Unknown;

    std::uint32_t validFlags = 0;

    static constexpr std::uint32_t ValidEnvelope = 1u << 0;
    static constexpr std::uint32_t ValidPitch = 1u << 1;
    static constexpr std::uint32_t ValidSpectral = 1u << 2;
    static constexpr std::uint32_t ValidHnr = 1u << 3;
    static constexpr std::uint32_t ValidVibrato = 1u << 4;
    static constexpr std::uint32_t ValidActiveNotes = 1u << 5;
    static constexpr std::uint32_t ValidBass = 1u << 6;
    static constexpr std::uint32_t ValidTempo = 1u << 7;
    static constexpr std::uint32_t ValidKey = 1u << 8;

    static constexpr ModulationFrame neutral() noexcept {
        ModulationFrame f{};
        f.frameIndex = 0;
        f.revision = 0;
        f.freqHz = 0.0f;
        f.midiNote = -1;
        f.centsDeviation = 0.0f;
        f.pitchConfidence = 0.0f;
        f.voiced = false;
        f.vocalEnvelope = 0.0f;
        f.vocalRmsDb = -120.0f;
        f.spectralCentroidHz = 0.0f;
        f.spectralFlatness = 0.0f;
        f.hnrDb = 0.0f;
        f.vibratoRateHz = 0.0f;
        f.bpm = 120.0f;
        f.beatPhase = 0.0f;
        f.bassMidiNote = -1;
        f.activeNoteCount = 0;
        f.keyRoot = 0;
        f.scale = Scale::Unknown;
        f.validFlags = 0;
        return f;
    }
};

static_assert(std::is_trivially_copyable_v<ActiveNote>, "ActiveNote must be trivially copyable");
static_assert(std::is_standard_layout_v<ActiveNote>, "ActiveNote must be standard layout");
static_assert(std::is_trivially_copyable_v<ModulationFrame>,
              "ModulationFrame must be trivially copyable");
static_assert(std::is_standard_layout_v<ModulationFrame>,
              "ModulationFrame must be standard layout");

} // namespace dsp::m5
