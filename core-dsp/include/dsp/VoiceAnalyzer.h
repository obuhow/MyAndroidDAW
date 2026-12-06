#pragma once

#include "dsp/DynamicBiquadEQ.h"
#include "dsp/SidechainUnmasker.h"

#include <cstddef>
#include <utility>
#include <vector>

namespace dsp {

// Result of one offline vocal analysis (Spec 014).
//
// The analyser measures the recording itself: the formant peaks come from the LTAS
// of the clip, not from the style preset. The suggested bands are the starting
// profiles of the M4 workflow (Dynamic EQ on the vocal, unmasking on the keys).
struct VoiceAnalysis {
    // Measured formant peaks: (frequency in Hz, LTAS magnitude in dB).
    std::vector<std::pair<float, float>> formants;
    // Problem zones of the M4 profile: 150-300 Hz, 500-1000 Hz, 6-9 kHz.
    bool boom = false;
    bool resonance = false;
    bool sibilance = false;
    // Suggested vocal cuts (Dynamic EQ) derived from the problem zones.
    std::vector<DynamicBandConfig> dynamicBands;
    // Suggested keys carve (static) derived from the measured formants.
    std::vector<StaticCarveBand> staticCarveBands;
    // Suggested keys sidechain bands derived from the measured formants.
    std::vector<SidechainBandConfig> sidechainBands;

    [[nodiscard]] bool empty() const noexcept { return formants.empty(); }
};

// Offline analyser of a vocal clip.
//
// It runs on a worker thread (never in the audio callback): the LTAS of the clip is
// computed with the existing FftAnalyzer and the measured formants are turned into
// the starting profiles of the smart-mixing chain.
class VoiceAnalyzer {
  public:
    explicit VoiceAnalyzer(double sampleRate = 48000.0) noexcept;

    void setSampleRate(double sampleRate) noexcept;

    // Analyses a mono buffer; [mono] may be nullptr, the result is then empty.
    VoiceAnalysis analyze(const float *mono, std::size_t numFrames) noexcept;
    VoiceAnalysis analyze(const std::vector<float> &mono) noexcept {
        return analyze(mono.empty() ? nullptr : mono.data(), mono.size());
    }

  private:
    double sampleRate_ = 48000.0;
};

} // namespace dsp
