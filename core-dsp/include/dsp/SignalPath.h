#pragma once

#include "dsp/ChannelEq.h"
#include "dsp/DynamicBiquadEQ.h"
#include "dsp/MasterLimiter.h"
#include "dsp/Mixer.h"
#include "dsp/SidechainUnmasker.h"
#include "dsp/SmartReverb.h"
#include "dsp/StereoReverb.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace dsp {

// Роль дорожки в миксе (Spec 014). Используется для шин по ролям и для
// Vocal–Synth unmasking: дорожки с ролью Vocal становятся ключом для синтезаторов.
enum class TrackRole : std::uint8_t {
    Vocal = 0,
    Synth = 1,
    Bass = 2,
    Drums = 3,
    Guitar = 4,
    Keys = 5,
    Other = 6,
};

// Снимок параметров одной дорожки для одного блока обработки. Указатели на
// PCM-данные принадлежат вызывающему и должны жить на время вызова process().
struct SignalPathTrack {
    const float *data = nullptr; // stereo interleaved (или mono -> дублируется)
    std::uint32_t channels = 2;
    std::size_t numFrames = 0;

    TrackMixParams mix{};
    ChannelEqParams eq{};
    bool eqActive = false;

    TrackRole role = TrackRole::Other;
    float reverbSend = 0.0f;

    // DynamicBiquadEQ (insert, только vocals).
    DynamicBandConfig dynamicEqBands[DynamicBiquadEQ::kMaxBands]{};
    std::size_t dynamicEqBandCount = 0;

    // Unmasking.
    UnmaskingMode unmaskMode = UnmaskingMode::Off;
    StaticCarveBand staticCarveBands[SidechainUnmasker::kMaxBands]{};
    std::size_t staticCarveBandCount = 0;
    SidechainBandConfig unmaskBands[SidechainUnmasker::kMaxBands]{};
    std::size_t unmaskBandCount = 0;
};

// Общий сигнальный тракт (Spec 014): микширование дорожек с учётом ролей,
// Vocal–Synth unmasking, send-шина реверберации, суммирование с лимитером.
// AudioEngine и OfflineMixdown вызывают только этот класс.
class SignalPath {
  public:
    SignalPath() = default;
    ~SignalPath() = default;

    SignalPath(const SignalPath &) = delete;
    SignalPath &operator=(const SignalPath &) = delete;

    void prepare(double sampleRate);
    void reset() noexcept;

    // Обработка одного блока. [tracks] — входные дорожки, [outStereo] — выход
    // (2 * numFrames float, interleaved). Параметры мастер-шины передаются
    // снимком. [styleIntensity] (0..2) масштабирует глубину всех вырезов стиля
    // (Dynamic EQ, Static Carve, Sidechain unmasking); 0 — полный bypass стиля.
    void process(std::span<const SignalPathTrack> tracks, float *outStereo, std::size_t numFrames,
                 float masterGain, const MasterLimiterParams &limiterParams,
                 const SmartReverbParams &reverbParams, float styleIntensity = 1.0f) noexcept;

    [[nodiscard]] float lastMasterGainReductionDb() const noexcept {
        return lastMasterGainReductionDb_;
    }
    [[nodiscard]] float lastUnmaskReductionDb() const noexcept { return lastUnmaskReductionDb_; }
    [[nodiscard]] float lastDynamicBandReductionDb(std::size_t band) const noexcept;
    [[nodiscard]] float lastUnmaskBandReductionDb(std::size_t band) const noexcept;

  private:
    double sampleRate_ = 48000.0;
    bool prepared_ = false;

    Mixer mixer_{};
    MasterLimiter limiter_{};
    SmartReverb smartReverb_{};
    StereoReverb stereoReverb_{};
    SidechainUnmasker unmasker_{};
    std::array<DynamicBiquadEQ, kMaxTracks> vocalEq_{};

    static constexpr std::size_t kMaxFrames = 4096;
    std::array<std::vector<float>, kMaxTracks> trackScratch_{};
    std::vector<float> sendBuffer_;
    std::vector<float> vocalKey_;

    std::array<TrackBufferView, kMaxTracks> views_{};
    std::array<TrackMixParams, kMaxTracks> mixParams_{};

    // Spec 014: mute/solo gate. The target is computed once per block and approached
    // sample by sample, so switching solo or mute never steps the waveform.
    std::array<float, kMaxTracks> trackGateGain_{};
    std::array<bool, kMaxTracks> trackGatePresent_{};
    float gateRampStep_ = 1.0f;
    bool gatePrimed_ = false;

    float lastMasterGainReductionDb_ = 0.0f;
    float lastUnmaskReductionDb_ = 0.0f;
    std::array<float, DynamicBiquadEQ::kMaxBands> lastDynamicReductionDb_{};
    std::array<float, SidechainUnmasker::kMaxBands> lastUnmaskReductionDbPerBand_{};
};

} // namespace dsp