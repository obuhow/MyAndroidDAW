#pragma once

#include "dsp/m5/HarmonicContextTimeline.h"
#include "dsp/m5/KeysWetRouting.h"
#include "dsp/m5/RenderedWetTimeline.h"

#include <memory>

namespace dsp::m5 {

struct KeysWetRenderRequest {
    RenderedWetIdentity identity;
    // Interleaved post-send Keys and optional detector-only vocal PCM, both
    // beginning at identity.startSample. Zero pad past the supplied frames.
    std::span<const float> keysSend;
    std::span<const float> duckKey;
    const ModulationTimeline *modulation = nullptr;
    const HarmonicContextTimeline *harmonic = nullptr;
    KeysWetConfig initial;
    std::span<const KeysWetChange> changes; // Strictly increasing; inside the render after start.
};

struct KeysWetRenderResult {
    RenderedWetStatus status;
    std::unique_ptr<const RenderedWetTimeline> timeline;
};

class KeysTailRenderer {
  public:
    static constexpr std::size_t kMaxWorkingBytes = 128u * 1024u * 1024u;

    // Offline only. Each render starts with fresh reverb at startSample; vocal
    // control is replayed from zero. No partial result is published.
    static KeysWetRenderResult render(const KeysWetRenderRequest &request,
                                      PitchRenderCancellation cancellation = {});
};

} // namespace dsp::m5
