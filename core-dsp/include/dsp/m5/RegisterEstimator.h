#pragma once

#include "dsp/m5/VoiceProfile.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace dsp::m5 {

class RegisterEstimator {
  public:
    // Append only: authored Manual with no selected profile is not Auto.
    enum class Mode { Auto, ManualChest, ManualFalsetto, ManualUnspecified };
    enum class RegisterMode { Auto, ManualChest, ManualFalsetto, ManualUnspecified };

    struct Config {
        double sampleRate = 48000.0;
    };

    RegisterEstimator();
    explicit RegisterEstimator(double sampleRate);
    explicit RegisterEstimator(const Config &cfg);
    RegisterEstimator(const VoiceProfile &chest, const VoiceProfile &falsetto);
    RegisterEstimator(const VoiceProfile &chest, const VoiceProfile &falsetto, const Config &cfg);

    void reset() noexcept;
    void setSampleRate(double sr) noexcept;
    void setProfiles(const VoiceProfile &chest, const VoiceProfile &falsetto) noexcept;
    void setChestProfile(const VoiceProfile &p) noexcept;
    void setFalsettoProfile(const VoiceProfile &p) noexcept;
    bool setProfile(VoiceProfileIdentity identity, const VoiceProfile &p) noexcept;

    struct Result {
        enum class Label { Unknown, Chest, Falsetto };
        double balance = 0.5;
        double activity = 0.0;
        double confidence = 0.0;
        bool neutral = true;
        bool valid = false;
        Label label = Label::Unknown;
    };

    Result estimate(const ModulationFrame &frame, Mode mode = Mode::Auto,
                    std::int64_t sampleIndex = -1) noexcept;
    Result estimate(double f0, double centroid, double flatness, double hnr, double pitchConfidence,
                    bool voiced, std::uint32_t validFlags, Mode mode = Mode::Auto,
                    std::int64_t sampleIndex = -1) noexcept;
    Result estimate(const std::array<double, 4> &x, double pitchConfidence, bool voiced,
                    std::uint32_t validFlags, Mode mode = Mode::Auto,
                    std::int64_t sampleIndex = -1) noexcept;

    static Result estimate(const VoiceProfile &chest, const VoiceProfile &falsetto,
                           const ModulationFrame &frame, Mode mode = Mode::Auto,
                           double sampleRate = 48000.0, std::int64_t sampleIndex = -1) noexcept;
    static Result estimate(const VoiceProfile &chest, const VoiceProfile &falsetto, double f0,
                           double centroid, double flatness, double hnr, double pitchConfidence,
                           bool voiced, std::uint32_t validFlags, Mode mode = Mode::Auto,
                           double sampleRate = 48000.0, std::int64_t sampleIndex = -1) noexcept;

    Mode mode() const noexcept { return mode_; }
    void setMode(Mode m) noexcept { mode_ = m; }

    // Candidate must still be active at this sample for the label to change.
    [[nodiscard]] std::optional<std::int64_t> pendingChangeSample() const noexcept;

  private:
    Config cfg_{};
    Mode mode_ = Mode::Auto;
    VoiceProfile chest_{};
    VoiceProfile falsetto_{};
    bool hasChest_ = false;
    bool hasFalsetto_ = false;

    std::uint64_t lastRevision_ = 0;
    bool hasRevision_ = false;

    // Hysteresis state.
    enum class Label { Unknown, Chest, Falsetto };
    Label currentLabel_ = Label::Unknown;
    Label pendingLabel_ = Label::Unknown;
    bool hasPending_ = false;
    std::int64_t pendingStartSample_ = 0;

    void updateHysteresis(Result &r, std::int64_t sampleIndex) noexcept;
};

} // namespace dsp::m5
