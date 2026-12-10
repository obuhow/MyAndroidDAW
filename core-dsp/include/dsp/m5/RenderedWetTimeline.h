#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace dsp::m5 {

enum class RenderedWetStatus { Ready, Missing, Stale, Cancelled, Failed };

struct RenderedWetIdentity {
    static constexpr std::uint32_t kAlgorithmVersion = 1;

    std::uint64_t keysRevision = 0;
    std::uint64_t duckKeyRevision = 0;    // 0 means absent.
    std::uint64_t modulationRevision = 0; // 0 means neutral.
    std::uint64_t harmonicRevision = 0;   // 0 means no bass changes.
    std::uint64_t settingsRevision = 0;   // Includes all scheduled reverb and tail settings.
    std::int64_t startSample = 0;
    std::int64_t endSample = 0;
    int sampleRate = 48000;
    std::uint32_t algorithmVersion = kAlgorithmVersion;

    bool operator==(const RenderedWetIdentity &) const = default;
};

class KeysTailRenderer;

class RenderedWetTimeline {
  public:
    static constexpr std::size_t kMaxPcmBytes = 64u * 1024u * 1024u;

    RenderedWetTimeline(const RenderedWetTimeline &) = delete;
    RenderedWetTimeline &operator=(const RenderedWetTimeline &) = delete;
    const RenderedWetIdentity &identity() const noexcept { return identity_; }

  private:
    friend class KeysTailRenderer;
    friend class RenderedWetReader;
    RenderedWetTimeline(RenderedWetIdentity identity, std::vector<float> &&pcm) noexcept;

    const RenderedWetIdentity identity_;
    const std::vector<float> pcm_;
};

class RenderedWetReader {
  public:
    static constexpr std::size_t kMaxReadFrames = 4096;

    // Borrowed; publication and reclamation belong to the caller, off the audio thread.
    explicit RenderedWetReader(const RenderedWetTimeline *timeline = nullptr) noexcept
        : timeline_(timeline) {}

    // Output is interleaved stereo. Partial reads zero-pad; disjoint reads return Missing.
    // Oversized/misaligned blocks return Failed and are left untouched.
    RenderedWetStatus read(const RenderedWetIdentity &expected, std::int64_t startSample,
                           std::span<float> output) const noexcept;

  private:
    const RenderedWetTimeline *timeline_;
};

} // namespace dsp::m5
