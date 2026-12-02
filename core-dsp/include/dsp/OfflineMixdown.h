#pragma once

#include "dsp/Mixer.h"
#include "dsp/WavFile.h"

#include <span>
#include <string>

namespace dsp {

struct MixdownTrackSpec {
    std::string wavPath;       // Path to input WAV file
    TrackMixParams params;     // Mix parameters for this track
};

struct MixdownResult {
    bool ok = false;           // True if mixdown completed successfully
    std::size_t framesWritten = 0;  // Number of frames written to output
    float peakLinear = 0.0f;   // Peak absolute sample value in linear scale (0.0 to 1.0+)
    std::string error;         // Error message if ok == false
};

// Performs offline mixdown of multiple WAV tracks into a single stereo WAV file.
//
// Parameters:
//   tracks: Array of track specifications (path + mix params)
//   outputWavPath: Path to output WAV file
//   outputFormat: WAV format (Pcm24 or Float32)
//   masterGain: Master gain applied to final mix (default 1.0f)
//   blockSize: Number of frames to process per block (default 1024)
//
// Returns:
//   MixdownResult with ok=true on success, or ok=false with error message.
//
// Behavior:
//   - Opens all input WAV files using WavReader
//   - Validates that all tracks have the same sample rate
//   - Reads tracks in blocks of blockSize frames
//   - Shorter tracks are padded with silence after EOF
//   - Mixes using Mixer::mixBlock
//   - Writes stereo output using WavWriter
//   - Tracks peak level across all blocks
MixdownResult exportMixToWav(std::span<const MixdownTrackSpec> tracks,
                             const std::string& outputWavPath,
                             WavFormat outputFormat,
                             float masterGain = 1.0f,
                             std::size_t blockSize = 1024);

} // namespace dsp