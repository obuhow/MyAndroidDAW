#pragma once

#include "dsp/m5/HarmonicContextTimeline.h"
#include "dsp/m5/KeysWetRouting.h"
#include "dsp/m5/M5ControlProvider.h"
#include "dsp/m5/M5RenderSession.h"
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
    const ModulationControlProvider *modulationProvider = nullptr;
    const HarmonicControlProvider *harmonicProvider = nullptr;
    const struct KeysWetRenderObserver *observer = nullptr;
};

// Optional non-RT witness hooks. Callers must provide preallocated state; the
// renderer only invokes callbacks and never allocates or logs for observation.
struct KeysWetRenderObserver {
    void *context = nullptr;
    void (*generationCreated)(void *, const KeysWetRouting::Generation &) noexcept = nullptr;
    void (*generationRetired)(void *, const KeysWetRouting::Generation &) noexcept = nullptr;
    void (*retirementCompleted)(void *, const KeysWetRouting::Generation &) noexcept = nullptr;
    void (*generationExcited)(void *, const KeysWetRouting::Generation &,
                              double) noexcept = nullptr;
};

struct KeysWetRenderResult {
    RenderedWetStatus status;
    std::unique_ptr<const RenderedWetTimeline> timeline;
};

struct KeysWetStreamRequest {
    RenderedWetIdentity identity;
    const ModulationTimeline *modulation = nullptr;
    const HarmonicContextTimeline *harmonic = nullptr;
    KeysWetConfig initial;
    std::span<const KeysWetChange> changes;

    void *context = nullptr;
    // Absolute project coordinates. Each source fills an entire interleaved
    // block, including zero padding. The duck key is optional.
    bool (*readSend)(void *, std::int64_t, std::span<float>) = nullptr;
    bool (*readDuckKey)(void *, std::int64_t, std::span<float>) = nullptr;
    // Adds one interleaved contribution to an initially zero backing store;
    // sample ranges can overlap and the cursor can rewind between generations.
    bool (*accumulate)(void *, std::int64_t, std::span<const float>) = nullptr;
    const ModulationControlProvider *modulationProvider = nullptr;
    const HarmonicControlProvider *harmonicProvider = nullptr;
    const KeysWetRenderObserver *observer = nullptr;
};

class KeysTailRenderer {
  public:
    static constexpr std::size_t kMaxWorkingBytes = 128u * 1024u * 1024u;

    // Offline only. Each render starts with fresh reverb at startSample; vocal
    // control is replayed from zero. No partial result is published.
    static KeysWetRenderResult render(const KeysWetRenderRequest &request,
                                      PitchRenderCancellation cancellation = {});

    // Fixed working storage even when the complete PCM exceeds the legacy cap.
    // The caller owns the temporary backing store; discard unless Ready.
    static RenderedWetStatus
    renderContinuous(const KeysWetStreamRequest &request,
                     std::size_t partition = M5RenderSession::kMaxPartition,
                     PitchRenderCancellation cancellation = {});
};

} // namespace dsp::m5
