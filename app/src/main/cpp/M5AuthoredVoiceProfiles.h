#pragma once

#include "dsp/StylePresetTransaction.h"
#include "dsp/m5/VoiceProfileProjection.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace daw {

// Portable bands/mode plus project-only sections. No calibration statistics.
struct M5AuthoredVoiceProfiles {
    std::int32_t presentMask = 0, active = 0;
    // 0=Manual, 1=Auto intent; active=0 is unspecified, never Auto.
    std::int32_t mode = 0;
    std::array<std::array<float, dsp::DynamicBiquadEQ::kMaxBands * 8>, 2> vocal{};
    std::array<std::array<float, dsp::SidechainUnmasker::kMaxBands * 8>, 2> keys{};
    std::array<std::size_t, 2> vocalSizes{}, keysSizes{};
    std::size_t sectionCount = 0;
    // Ordered half-open [start,end), profile 1=Chest / 2=Falsetto.
    std::array<std::array<std::int64_t, 3>, dsp::m5::VoiceProfileProjectionConfig::kMaxSections>
        sections{};
    bool operator==(const M5AuthoredVoiceProfiles &) const = default;

    // Non-RT conversion/admission seam. Leaves destination unchanged on failure;
    // on success replaces it with a disabled 48 kHz candidate, no base bands and
    // no calibration. The caller supplies an owning settings revision. This does
    // not authorize activation, provide Auto availability, or apply M4 controls.
    [[nodiscard]] bool stageProjection(dsp::m5::VoiceProfileProjectionConfig &destination,
                                       std::uint64_t settingsRevision) const noexcept {
        using namespace dsp::m5;
        static_assert(dsp::SidechainUnmasker::kMaxBands <= VoiceProfile::kMaxBands);
        static_assert(dsp::DynamicBiquadEQ::kMaxBands == VoiceProfile::kMaxBands);
        if (presentMask < 0 || presentMask > 3 || mode < 0 || mode > 1 || active < 0 ||
            active > 2 || (active != 0 && !(presentMask & (1 << (active - 1)))) ||
            sectionCount > sections.size())
            return false;
        VoiceProfileProjectionConfig next{};
        next.revision = settingsRevision;
        next.mode = mode == 1     ? RegisterEstimator::Mode::Auto
                    : active == 1 ? RegisterEstimator::Mode::ManualChest
                    : active == 2 ? RegisterEstimator::Mode::ManualFalsetto
                                  : RegisterEstimator::Mode::ManualUnspecified;
        next.sectionCount = sectionCount;
        for (std::size_t i = 0; i < sectionCount; ++i) {
            const auto &section = sections[i];
            if (section[0] < 0 || section[1] <= section[0] ||
                (i != 0 && sections[i - 1][1] > section[0]) || (section[2] != 1 && section[2] != 2))
                return false;
            next.sections[i] = {section[0], section[1],
                                section[2] == 1 ? VoiceProfileIdentity::Chest
                                                : VoiceProfileIdentity::Falsetto};
        }
        for (std::size_t i = 0; i < 2; ++i) {
            const auto nv = vocalSizes[i], nk = keysSizes[i];
            if (nv > vocal[i].size() || nk > keys[i].size() ||
                (!(presentMask & (1 << i)) && (nv != 0 || nk != 0)))
                return false;
            dsp::StyleSnapshotData decoded{};
            constexpr std::array<float, 11> neutralReverb{50, 10000, 0, -20, 1, 5, 100, 1, 0, 0, 0};
            if (!dsp::stageStylePreset(decoded, std::span(vocal[i]).first(nv),
                                       std::span(keys[i]).first(nk), neutralReverb, true, true, 2,
                                       false))
                return false;
            auto &profile = i == 0 ? next.chest : next.falsetto;
            profile.identity =
                i == 0 ? VoiceProfileIdentity::Chest : VoiceProfileIdentity::Falsetto;
            profile.present = (presentMask & (1 << i)) != 0;
            profile.dynamicBandCount = decoded.dynamicEqBandCount;
            profile.dynamicBands = decoded.dynamicEqBands;
            profile.sidechainBandCount = decoded.unmaskBandCount;
            profile.sidechainBands = {};
            std::copy_n(decoded.unmaskBands.begin(), decoded.unmaskBandCount,
                        profile.sidechainBands.begin());
        }
        next.hasChest = next.chest.present;
        next.hasFalsetto = next.falsetto.present;
        destination = next;
        return true;
    }
};

} // namespace daw
