#include "dsp/SignalPath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <span>

namespace {
constexpr int kRate = 48000;
constexpr std::size_t kFrames = 64;
constexpr float kRawBass = 0.25F;
constexpr float kTunedBass = kRawBass * 0.7071067811865475244F;
using Block = std::array<float, 2 * kFrames>;

dsp::m5::M5PcmStatus readTunedBass(void *context, std::int64_t sample,
                                   std::span<float> output) noexcept {
    if (sample != 0 || output.size() != 2 * kFrames)
        return dsp::m5::M5PcmStatus::Invalid;
    const auto &tuned = *static_cast<const Block *>(context);
    std::copy(tuned.begin(), tuned.end(), output.begin());
    return dsp::m5::M5PcmStatus::Ready;
}
} // namespace

int main() {
    auto path = std::make_unique<dsp::SignalPath>();
    Block pcm{}, tuned{}, m4{}, m5{};
    pcm.fill(kRawBass);
    tuned.fill(kTunedBass);
    // This is the descriptor AudioEngine sends for a timeline TrackRole::Bass.
    const std::array tracks{dsp::SignalPathTrack{
        .data = pcm.data(), .numFrames = kFrames, .trackIndex = 0, .role = dsp::TrackRole::Bass}};

    path->prepare(kRate);
    path->process(tracks, m4.data(), kFrames, 1.0F, {}, {});

    path->prepare(kRate);
    dsp::m5::M5SignalPathConfig config{};
    config.enabled = true;
    config.requireModulation = config.requireHarmonic = false;
    config.tunedBass = {&tuned, readTunedBass, 1, 1, kRate, 0, kFrames, true};
    if (!path->configureM5(config) || !path->m5Applied() || path->m5LatencySamples() != 0)
        return 2;

    path->process(tracks, m5.data(), kFrames, 1.0F, {}, {});
    constexpr float tolerance = 2e-6F;
    bool replacement = true;
    for (std::size_t sample = 0; sample < m4.size(); ++sample) {
        if (!std::isfinite(m4[sample]) || !std::isfinite(m5[sample]) ||
            std::abs(m4[sample] - kTunedBass) > tolerance)
            return 2;
        replacement &= std::abs(m5[sample] - kTunedBass) <= tolerance;
    }
    std::printf("samples=%zu expected=%.9g M4=%.9g M5=%.9g delta=%.9g\n", m4.size(), kTunedBass,
                m4.front(), m5.front(), m5.front() - m4.front());
    return replacement ? 0 : 1;
}
