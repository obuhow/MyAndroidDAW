#pragma once

#include <cstdint>
#include <string>

namespace dsp::m5 {

// A value object for cache keys.  Revisions are deliberately separate: a request
// number alone is not sufficient to reject a late result after reopening a project.
struct M5RenderIdentity {
    std::uint64_t project = 0;
    std::uint64_t sourceRevision = 0;
    std::uint64_t settingsRevision = 0;
    std::uint64_t request = 0;
    std::int32_t sampleRate = 48000;
    std::int64_t startSample = 0;
    std::int64_t endSample = 0;
    std::uint64_t sourcePcm = 0;
    std::uint64_t clipGeometry = 0;
    std::uint64_t roles = 0;
    std::uint64_t leadVocal = 0;
    std::uint64_t modulation = 0;
    std::uint64_t harmonic = 0;
    std::uint64_t microTuner = 0;
    std::uint64_t reverb = 0;
    std::uint64_t tail = 0;
    std::uint32_t algorithm = 1;
    std::uint32_t cacheFormat = 1;

    bool valid() const noexcept {
        return project != 0 && sourceRevision != 0 && request != 0 && sampleRate > 0 &&
               startSample >= 0 && endSample >= startSample;
    }
    bool operator==(const M5RenderIdentity &) const = default;
};

// Finalized PCM is independent of the request and the generation of its resident pages.
inline bool matchesM5PcmBacking(const M5RenderIdentity &stored, const M5RenderIdentity &current,
                                bool keysWet) noexcept {
    if (stored == current)
        return true;
    const auto dependency = keysWet ? current.tail : current.sourcePcm;
    return dependency != 0 && dependency == (keysWet ? stored.tail : stored.sourcePcm) &&
           (keysWet || stored.microTuner == current.microTuner) &&
           stored.project == current.project && stored.sourceRevision == current.sourceRevision &&
           stored.sampleRate == current.sampleRate && stored.startSample == current.startSample &&
           stored.endSample == current.endSample && stored.algorithm == current.algorithm &&
           stored.cacheFormat == current.cacheFormat;
}

} // namespace dsp::m5
