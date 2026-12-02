#pragma once

#include "dsp/Mixer.h"
#include "dsp/WavFile.h"

#include <span>
#include <string>

namespace dsp {

struct MixdownTrackSpec {
    std::string wavPath;
    TrackMixParams params;
};

struct MixdownResult {
    bool ok = false;
    std::size_t framesWritten = 0;
    float peakLinear = 0.0f;
    std::string error;
};

MixdownResult exportMixToWav(std::span<const MixdownTrackSpec> tracks,
                             const std::string& outputWavPath,
                             WavFormat outputFormat,
                             float masterGain = 1.0f,
                             std::size_t blockSize = 1024);

}  // namespace dsp