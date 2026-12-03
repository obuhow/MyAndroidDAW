#pragma once

#include "dsp/ChannelEq.h"
#include "dsp/MasterLimiter.h"
#include "dsp/Mixer.h"
#include "dsp/WavFile.h"

#include <cstdint>
#include <span>
#include <string>

namespace dsp {

struct MixdownTrackSpec {
    std::string wavPath;
    TrackMixParams params;
    // Offset of the track on the timeline. The track outputs silence before this frame and
    // then starts reading the WAV file from its first sample. Defaults to zero, so existing
    // callers keep the previous behaviour.
    std::size_t startFrame = 0;
    // Non-destructive trim (Spec 006): the first frame of the WAV file that belongs to
    // this clip. The frames before it are skipped, the file itself stays untouched.
    std::size_t trimStartFrames = 0;
    // Length of the played fragment in frames. Zero means "until the end of the file".
    // Together with trimStartFrames this realises the timeline trim handles.
    std::size_t lengthFrames = 0;
    // Per-channel EQ (Spec 007). Kept after the timeline fields so that existing
    // positional aggregate initializers keep compiling; disabled by default, so
    // existing callers also keep the previous behaviour.
    ChannelEqParams eq{};
};

struct MixdownResult {
    bool ok = false;
    std::size_t framesWritten = 0;
    // Sample rate of the rendered file (all inputs share it; 0 on failure).
    std::uint32_t sampleRate = 0;
    float peakLinear = 0.0f;
    std::string error;
};

// The master limiter parameter (Spec 007) defaults to a disabled limiter, so
// every existing call site stays source-compatible.
MixdownResult exportMixToWav(std::span<const MixdownTrackSpec> tracks,
                             const std::string &outputWavPath, WavFormat outputFormat,
                             float masterGain = 1.0f, std::size_t blockSize = 1024,
                             const MasterLimiterParams &masterLimiter = {});

} // namespace dsp