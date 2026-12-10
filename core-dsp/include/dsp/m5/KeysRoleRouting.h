#pragma once

#include "dsp/Mixer.h"
#include "dsp/m5/M5Control.h"

#include <cstdint>
#include <vector>

namespace dsp::m5 {

enum class KeysClipRole { Riff, Bass };
enum class KeysMixSemantics { Raw, PostInsert };

struct KeysMixInput {
    std::span<const float> pcm;
    std::int64_t startSample = 0;
    std::uint32_t channels = 2;
    KeysClipRole role = KeysClipRole::Riff;
    KeysMixSemantics mixSemantics = KeysMixSemantics::PostInsert;
    TrackMixParams mix{};
};

struct KeysRoleOutputs {
    std::span<float> bass, riff, unified; // Equal-sized interleaved stereo, disjoint from inputs.
};

struct KeysRiffPolicy {
    float vocalCutDb = 0.0f; // [-12, 0], neutral by default.
    std::uint64_t expectedRevision = 0;
    ModulationFrame vocal{};
    bool anyProjectSolo = false; // Includes non-Keys tracks.
};

class KeysRoleRouting {
  public:
    static constexpr std::size_t kMaxBlockFrames = 4096;
    static constexpr std::size_t kMaxClips = 256;

    // Called off the audio thread. Invalid configuration leaves preparation unchanged.
    bool prepare(std::size_t maxBlockFrames);
    static bool validateConfig(std::span<const KeysMixInput> clips,
                               const KeysRiffPolicy &policy) noexcept;

    // No writes on failure. Raw inputs use Mixer gain/pan; PostInsert skips both.
    bool apply(std::span<const KeysMixInput> clips, std::int64_t startSample, KeysRoleOutputs out,
               const KeysRiffPolicy &policy = {}) noexcept;

  private:
    Mixer mixer_;
    std::vector<float> scratch_;
};

} // namespace dsp::m5
