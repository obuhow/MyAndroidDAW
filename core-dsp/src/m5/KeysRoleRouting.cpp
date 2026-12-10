#include "dsp/m5/KeysRoleRouting.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace dsp::m5 {
namespace {

bool overlaps(std::span<const float> a, std::span<const float> b) noexcept {
    const std::less<const float *> before;
    return !a.empty() && !b.empty() && before(a.data(), b.data() + b.size()) &&
           before(b.data(), a.data() + a.size());
}

float finite(float sample) noexcept { return std::isfinite(sample) ? sample : 0.0f; }

} // namespace

bool KeysRoleRouting::prepare(std::size_t maxBlockFrames) {
    if (maxBlockFrames == 0 || maxBlockFrames > kMaxBlockFrames)
        return false;
    scratch_.resize(2 * maxBlockFrames);
    return true;
}

bool KeysRoleRouting::validateConfig(std::span<const KeysMixInput> clips,
                                     const KeysRiffPolicy &policy) noexcept {
    if (clips.size() > kMaxClips || !std::isfinite(policy.vocalCutDb) || policy.vocalCutDb < -12 ||
        policy.vocalCutDb > 0)
        return false;
    for (const auto &clip : clips) {
        if (clip.startSample < 0 || (clip.channels != 1 && clip.channels != 2) ||
            clip.pcm.size() % clip.channels != 0 ||
            clip.pcm.size() / clip.channels >
                static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max() -
                                           clip.startSample) ||
            (clip.role != KeysClipRole::Riff && clip.role != KeysClipRole::Bass))
            return false;
        if (clip.mixSemantics == KeysMixSemantics::PostInsert) {
            if (clip.channels != 2)
                return false;
        } else if (clip.mixSemantics != KeysMixSemantics::Raw || !std::isfinite(clip.mix.gain) ||
                   clip.mix.gain < 0 || !std::isfinite(clip.mix.pan) ||
                   std::abs(clip.mix.pan) > 1) {
            return false;
        }
    }
    return true;
}

bool KeysRoleRouting::apply(std::span<const KeysMixInput> clips, std::int64_t startSample,
                            KeysRoleOutputs out, const KeysRiffPolicy &policy) noexcept {
    const auto size = out.bass.size();
    if (scratch_.empty() || size > scratch_.size() || size % 2 != 0 || out.riff.size() != size ||
        out.unified.size() != size || startSample < 0 ||
        startSample >
            std::numeric_limits<std::int64_t>::max() - static_cast<std::int64_t>(size / 2) ||
        overlaps(out.bass, out.riff) || overlaps(out.bass, out.unified) ||
        overlaps(out.riff, out.unified) || !validateConfig(clips, policy))
        return false;
    bool solo = policy.anyProjectSolo;
    for (const auto &clip : clips) {
        if (overlaps(clip.pcm, out.bass) || overlaps(clip.pcm, out.riff) ||
            overlaps(clip.pcm, out.unified))
            return false;
        solo = solo || clip.mix.solo;
    }

    std::fill(out.bass.begin(), out.bass.end(), 0.0f);
    std::fill(out.riff.begin(), out.riff.end(), 0.0f);
    const auto blockEnd = startSample + static_cast<std::int64_t>(size / 2);
    for (const auto &clip : clips) {
        if (!(solo ? clip.mix.solo : !clip.mix.muted))
            continue;
        const auto first = std::max(startSample, clip.startSample);
        const auto end =
            std::min(blockEnd,
                     clip.startSample + static_cast<std::int64_t>(clip.pcm.size() / clip.channels));
        if (first >= end)
            continue;
        const auto frames = static_cast<std::size_t>(end - first);
        const auto *pcm = clip.pcm.data() + (first - clip.startSample) * clip.channels;
        if (clip.mixSemantics == KeysMixSemantics::Raw) {
            const TrackBufferView track{pcm, clip.channels, frames};
            mixer_.mixBlock({&track, 1}, {&clip.mix, 1}, scratch_.data(), frames);
            pcm = scratch_.data();
        }
        auto bus = clip.role == KeysClipRole::Bass ? out.bass : out.riff;
        auto *destination = bus.data() + 2 * (first - startSample);
        for (std::size_t i = 0; i < 2 * frames; ++i)
            destination[i] += finite(pcm[i]);
    }

    const auto &vocal = policy.vocal;
    const bool adapt = policy.expectedRevision != 0 && vocal.revision == policy.expectedRevision &&
                       (vocal.validFlags & ModulationFrame::ValidEnvelope) &&
                       std::isfinite(vocal.vocalEnvelope) && vocal.vocalEnvelope >= 0 &&
                       vocal.vocalEnvelope <= 1;
    const float riffGain = adapt ? dbToLinear(policy.vocalCutDb * vocal.vocalEnvelope) : 1.0f;
    for (std::size_t i = 0; i < size; ++i) {
        out.riff[i] *= riffGain;
        out.unified[i] = out.bass[i] + out.riff[i];
    }
    return true;
}

} // namespace dsp::m5
