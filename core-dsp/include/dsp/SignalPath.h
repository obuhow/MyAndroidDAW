#pragma once

#include "dsp/ChannelEq.h"
#include "dsp/DynamicBiquadEQ.h"
#include "dsp/MasterLimiter.h"
#include "dsp/Mixer.h"
#include "dsp/ReductionPublication.h"
#include "dsp/SidechainUnmasker.h"
#include "dsp/SmartReverb.h"
#include "dsp/StereoReverb.h"
#include "dsp/m5/M5SignalPath.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace dsp {

enum class ReverbMode { Off, Stereo, Smart };

inline const ReverbParams &stereoReverbParams(const SmartReverbParams &params) noexcept {
    // Older callers supply ordinary reverb in the nested settings with Smart disabled.
    if (!params.enabled && params.reverb.enabled) {
        return params.reverb;
    }
    return params.masterReverb;
}

inline ReverbMode effectiveReverbMode(const SmartReverbParams &params, bool styleBypass) noexcept {
    if (params.enabled && !styleBypass) {
        return ReverbMode::Smart;
    }
    return stereoReverbParams(params).enabled ? ReverbMode::Stereo : ReverbMode::Off;
}

// Роль дорожки в миксе (Spec 014). Dry Vocal служит ключом для шины Keys.
enum class TrackRole : std::uint8_t {
    Vocal = 0,
    Synth = 1,
    Bass = 2,
    Drums = 3,
    Guitar = 4,
    Keys = 5,
    Other = 6,
};

enum class M5KeysRole : std::uint8_t { Riff, Bass };

// Снимок параметров одной дорожки для одного блока обработки. Указатели на
// PCM-данные принадлежат вызывающему и должны жить на время вызова process().
struct SignalPathTrack {
    const float *data = nullptr; // stereo interleaved (или mono -> дублируется)
    std::uint32_t channels = 2;
    std::size_t numFrames = 0;

    // Stable DSP slot (0..kMaxTracks-1), unique within each block. Legacy callers
    // may omit it and use an index alias below or their fixed position in the span.
    std::size_t trackIndex = static_cast<std::size_t>(-1);
    // With an explicit trackIndex, this identifies its owner (or generation).
    // Change it on slot reuse, never on clip edits or temporary absence.
    std::size_t trackId = static_cast<std::size_t>(-1);
    std::size_t trackSlot = static_cast<std::size_t>(-1);
    std::size_t stableTrackIndex = static_cast<std::size_t>(-1);
    std::size_t id = static_cast<std::size_t>(-1);

    TrackMixParams mix{};
    ChannelEqParams eq{};
    bool eqActive = false;

    TrackRole role = TrackRole::Other;
    M5KeysRole m5KeysRole = M5KeysRole::Riff;
    std::int32_t sourceTrackIndex = -1;
    float reverbSend = 0.0f;

    // DynamicBiquadEQ (insert, только vocals).
    DynamicBandConfig dynamicEqBands[DynamicBiquadEQ::kMaxBands]{};
    std::size_t dynamicEqBandCount = 0;

    // Снимок общего стиля шины Keys; Live и Export копируют его в Keys-дорожки.
    UnmaskingMode unmaskMode = UnmaskingMode::Off;
    StaticCarveBand staticCarveBands[SidechainUnmasker::kMaxBands]{};
    std::size_t staticCarveBandCount = 0;
    SidechainBandConfig unmaskBands[SidechainUnmasker::kMaxBands]{};
    std::size_t unmaskBandCount = 0;
};

// Общий сигнальный тракт (Spec 014): микширование дорожек с учётом ролей,
// unmasking шины Keys, send-шина реверберации, суммирование с лимитером.
// AudioEngine и OfflineMixdown вызывают только этот класс.
class SignalPath {
  public:
    // Maximum number of frames processed in a single call to process().
    static constexpr std::size_t kMaxFrames = 4096;

    SignalPath() = default;
    ~SignalPath() = default;

    SignalPath(const SignalPath &) = delete;
    SignalPath &operator=(const SignalPath &) = delete;

    void prepare(double sampleRate);
    void reset() noexcept;

    // M5 topology is selected at a stopped boundary. Sources in config are
    // borrowed immutable objects and must outlive detachment at another boundary.
    bool configureM5(const m5::M5SignalPathConfig &config,
                     m5::M5MetadataAllocator<float> allocator = {});
    // Stopped boundary only. A fresh configureM5 is required to apply M5 again.
    void detachM5() noexcept;
    // Audio-thread block gate. Does not change the attached configuration or its lifetime.
    void setM5BlockEnabled(bool enabled) noexcept;
    // True when the ready M5 topology is enabled for the block. Processing may still
    // use the M4 fallback if an M5 dependency is unavailable for that block.
    [[nodiscard]] bool m5Applied() const noexcept { return m5Configured_; }
    void setM5ProjectSample(std::int64_t sample) noexcept {
        if (m5Path_ != nullptr)
            m5Path_->setProjectSample(sample);
    }
    [[nodiscard]] m5::M5PathStatus m5Status() const noexcept { return m5Status_; }
    // The caller keeps the graph alive; the callback publishes the observation atomically.
    [[nodiscard]] bool
    tryReadM5VoiceObservation(m5::VoiceProfileObservation &observation) const noexcept {
        return m5Path_ != nullptr && m5Path_->tryReadVoiceProfileObservation(observation);
    }
    void beginM5PostRoll() noexcept { m5Path_->beginPostRoll(); }
    [[nodiscard]] std::int64_t m5LatencySamples() const noexcept {
        return m5Configured_ ? m5Path_->latencySamples() : 0;
    }

    void setTapBuffer(float *buffer, std::size_t trackIndex) noexcept {
        tapBuffer_ = buffer;
        tapTrackIndex_ = trackIndex;
    }
    [[nodiscard]] std::size_t tappedFrames() const noexcept { return tapFrames_; }

    // Обработка одного блока. [tracks] — входные дорожки, [outStereo] — выход
    // (2 * numFrames float, interleaved). Параметры мастер-шины передаются
    // снимком. [styleIntensity] (0..2) масштабирует глубину всех вырезов стиля
    // (Dynamic EQ, Static Carve, Sidechain unmasking, SmartReverb); 0 — полный
    // bypass стиля. [styleBypass] — мгновенный A/B-bypass для прослушивания:
    // отключает SmartReverb, оставляя доступным обычный мастер-реверб.
    // Требует prepare(). Пустой [tracks] или нулевые посылы не прерывают хвост
    // активной реверберации.
    // With M5 enabled, an invalid project interval yields silence, consumes no
    // project frames and leaves the DSP state and last processing status intact.
    void process(std::span<const SignalPathTrack> tracks, float *outStereo, std::size_t numFrames,
                 float masterGain, const MasterLimiterParams &limiterParams,
                 const SmartReverbParams &reverbParams, float styleIntensity = 1.0f,
                 bool styleBypass = false) noexcept;

    // Текущая сглаженная «выраженность» стиля (диагностика и тесты).
    [[nodiscard]] float styleAmount() const noexcept { return styleAmount_; }

    // Порог тишины в dBFS (Spec 014): пока пик дорожки ниже порога, динамическая
    // обработка и unmasking не ослабляют полосы, а опубликованные ослабления
    // остаются нулевыми. Так кривая в UI и звук используют одно и то же решение.
    // Значение по умолчанию -50 dBFS; допускается диапазон [-120, 0].
    void setSilenceThresholdDb(float db) noexcept;
    [[nodiscard]] float silenceThresholdDb() const noexcept { return silenceThresholdDb_; }

    [[nodiscard]] float lastMasterGainReductionDb() const noexcept {
        return lastMasterGainReductionDb_;
    }
    [[nodiscard]] float lastUnmaskReductionDb() const noexcept { return lastUnmaskReductionDb_; }
    [[nodiscard]] float lastDynamicBandReductionDb(std::size_t band) const noexcept;
    [[nodiscard]] float lastDynamicBandReductionDb(std::size_t band,
                                                   std::size_t channel) const noexcept;
    [[nodiscard]] float lastDynamicBandReductionDb(std::size_t trackIndex, std::size_t trackId,
                                                   std::size_t band,
                                                   std::size_t channel) const noexcept;
    [[nodiscard]] float lastUnmaskBandReductionDb(std::size_t band) const noexcept;
    [[nodiscard]] ReductionFrame trackReductionFrame(std::size_t trackIndex,
                                                     std::uint64_t trackId) const noexcept;
    [[nodiscard]] ReductionFrame keysReductionFrame() const noexcept;

    // Last processed dry Vocal key, stereo interleaved. Read on the processing thread
    // before the next process(), reset() or prepare().
    [[nodiscard]] std::span<const float> lastDryVocalKey() const noexcept {
        return {vocalKey_.data(), 2 * vocalKeyFrames_};
    }

  private:
    double sampleRate_ = 48000.0;
    bool prepared_ = false;

    MasterLimiter limiter_{};
    SmartReverb smartReverb_{};
    StereoReverb stereoReverb_{};
    SidechainUnmasker unmasker_{};
    struct TrackState {
        DynamicBiquadEQ vocalEq{};
        std::array<DynamicBiquadEQ, 2> voiceProfileEq{};
        ChannelEq channelEq{};
        ChannelEq profileChannelEq{};
        ChannelEqParams lastEqParams{};
        std::size_t owner = static_cast<std::size_t>(-1);
        float gateGain = 1.0f;
        bool hasEqParams = false;
        bool wasPresent = false;
        std::array<std::array<float, 2>, DynamicBiquadEQ::kMaxBands> dynamicReductionDb{};
        std::size_t detectorChannels = 0;
        std::size_t profileChannels = 0;

        void reset(std::size_t newOwner) noexcept;
    };
    std::array<TrackState, kMaxTracks> trackStates_{};

    std::array<std::vector<float>, kMaxTracks> trackScratch_{};
    std::vector<float> vocalBus_;
    std::vector<float> m5VocalBus_;
    std::vector<float> m5VocalScratch_;
    std::vector<float> profileScratch_;
    std::array<int, kMaxFrames> voiceEqSelection_{};
    bool m5PreparedVoice_ = false;
    std::vector<float> keysBus_;
    std::vector<float> keysBassBus_;
    std::vector<float> keysRiffBus_;
    std::vector<float> otherBus_;
    std::vector<float> m5OtherBus_;
    std::vector<float> sendBuffer_;
    std::vector<float> keysSendBuffer_;
    std::vector<float> m5WetBuffer_;
    float *tapBuffer_ = nullptr;
    std::size_t tapTrackIndex_ = static_cast<std::size_t>(-1);
    std::size_t tapFrames_ = 0;
    std::vector<float> vocalKey_;
    std::size_t vocalKeyFrames_ = 0;
    std::unique_ptr<m5::M5SignalPath> m5Path_{};
    bool m5Configured_ = false;
    bool m5FallbackLatched_ = false;
    m5::M5PathStatus m5Status_ = m5::M5PathStatus::Disabled;

    // Spec 014: mute/solo gate. The target is computed once per block and approached
    // sample by sample, so switching solo or mute never steps the waveform.
    float gateRampStep_ = 1.0f;

    // Spec 014: style amount (0 = bypass, 1 = preset, 2 = double depth). It is smoothed
    // with a one-pole 10 ms so an A/B switch or an intensity jump cannot step the cuts.
    float styleAmount_ = 1.0f;
    bool styleAmountPrimed_ = false;
    // SmartReverb wet is ramped per stereo frame; a block-rate step on the wet
    // return is audible even when the EQ cuts are already smooth.
    float reverbStyleGain_ = 1.0f;
    float reverbRampCoeff_ = 1.0f;

    float silenceThresholdDb_ = -50.0f;

    float lastMasterGainReductionDb_ = 0.0f;
    float lastUnmaskReductionDb_ = 0.0f;
    std::array<std::array<float, 2>, DynamicBiquadEQ::kMaxBands> lastDynamicReductionDb_{};
    std::array<float, SidechainUnmasker::kMaxBands> lastUnmaskReductionDbPerBand_{};
    bool keysStyleProcessed_ = false;
};

} // namespace dsp
