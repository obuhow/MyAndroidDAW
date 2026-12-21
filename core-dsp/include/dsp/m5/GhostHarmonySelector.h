#pragma once

#include "dsp/m5/HarmonicContext.h"

namespace dsp::m5 {

struct GhostCandidate {
    int midi = -1;
    int interval = 0;
    int scoreTenths = 0;
};

struct GhostCommand {
    GhostCandidate candidate{};
    std::uint64_t revision = 0;
    double correctionCents = 0;
    float envelope = 0;
};

class GhostHarmonySelector {
  public:
    // Bit N permits the original interval of N semitones before octave folding.
    static constexpr int kAllIntervals = (1 << 3) | (1 << 4) | (1 << 8) | (1 << 9);

    struct Config {
        int sampleRate = 48000;
        bool allowSixths = true;
        bool justIntonation = false;
        int minSustainMs = 150;
        int intervalMask = kAllIntervals;
        bool operator==(const Config &) const = default;
    };

    // A sample-indexed snapshot of the accepted MicroTunerControl center.
    struct TuningCenter {
        std::uint64_t revision = 0;
        int midi = -1;
        double residualCents = 0;
        bool reliable = false;
    };

    bool prepare(const Config &config) noexcept;
    void reset() noexcept;
    void setRevision(std::uint64_t revision) noexcept { setRevisions(revision, revision); }
    void setRevisions(std::uint64_t vocal, std::uint64_t harmonic) noexcept;
    void updateVocal(const ModulationFrame &frame, std::int64_t sample, int hop,
                     const TuningCenter &center) noexcept;
    void updateVocal(const ModulationFrame &frame, std::int64_t sample, int hop) noexcept {
        updateVocal(frame, sample, hop, TuningCenter{});
    }
    void updateContext(const HarmonicContextFrame &frame, std::int64_t sample,
                       std::int64_t validUntil) noexcept;
    GhostCommand tick(std::int64_t sample) noexcept;

    static GhostCandidate choose(int vocalMidi, int bassMidi, int keyRoot, Scale scale,
                                 bool allowSixths, GhostCandidate previous = {},
                                 int intervalMask = kAllIntervals) noexcept;

  private:
    void withdraw() noexcept;

    Config config_{};
    std::array<double, 4> jiCents_{};
    std::uint64_t revision_ = 0;
    std::uint64_t harmonicRevision_ = 0;
    std::int64_t vocalTimestamp_ = -1;
    std::int64_t vocalUntil_ = -1;
    std::int64_t contextTimestamp_ = -1;
    std::int64_t contextUntil_ = -1;
    std::int64_t lastTick_ = -1;
    std::int64_t firstStable_ = -1;
    int vocalMidi_ = -1;
    int bassMidi_ = -1;
    int previousVocal_ = -1;
    int previousBass_ = -1;
    int keyRoot_ = 0;
    std::int64_t sustain_ = 0;
    Scale scale_ = Scale::Unknown;
    float envelope_ = 0;
    double residual_ = 0;
    GhostCandidate selected_{};
    bool dirty_ = true;
};

} // namespace dsp::m5
