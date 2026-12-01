#pragma once

#include <cstddef>
#include <cstdint>

namespace dsp {

enum class InputSource : std::uint8_t {
    MonoIn1,
    MonoIn2,
    StereoIn12,
};

class InputRouter final {
  public:
    // Input is interleaved stereo: L0, R0, L1, R1, ... . For mono sources,
    // outLeft receives the selected channel and outRight, when present, mirrors it.
    // Stereo input is deinterleaved, or averaged into outLeft when outRight is null.
    static void routeInterleavedStereo(const float *interleavedIn, std::size_t numFrames,
                                       InputSource source, float *outLeft,
                                       float *outRight) noexcept {
        if (interleavedIn == nullptr || outLeft == nullptr || numFrames == 0) {
            return;
        }

        switch (source) {
        case InputSource::MonoIn1:
            for (std::size_t frame = 0; frame < numFrames; ++frame) {
                const float sample = interleavedIn[2 * frame];
                outLeft[frame] = sample;
                if (outRight != nullptr) {
                    outRight[frame] = sample;
                }
            }
            return;

        case InputSource::MonoIn2:
            for (std::size_t frame = 0; frame < numFrames; ++frame) {
                const float sample = interleavedIn[2 * frame + 1];
                outLeft[frame] = sample;
                if (outRight != nullptr) {
                    outRight[frame] = sample;
                }
            }
            return;

        case InputSource::StereoIn12:
            for (std::size_t frame = 0; frame < numFrames; ++frame) {
                const float left = interleavedIn[2 * frame];
                const float right = interleavedIn[2 * frame + 1];
                if (outRight != nullptr) {
                    outLeft[frame] = left;
                    outRight[frame] = right;
                } else {
                    outLeft[frame] = 0.5F * (left + right);
                }
            }
            return;
        }
    }

    // Writes an interleaved destination. Mono sources can be written as one
    // channel or duplicated to stereo; stereo input can be preserved as stereo
    // or averaged when the destination has one channel. Other channel counts are
    // ignored so this real-time helper never allocates or throws.
    static void routeToInterleaved(const float *interleavedIn, std::size_t numFrames,
                                   InputSource source, float *outBuffer,
                                   std::uint32_t outChannels) noexcept {
        if (interleavedIn == nullptr || outBuffer == nullptr || numFrames == 0 ||
            (outChannels != 1 && outChannels != 2)) {
            return;
        }

        if (outChannels == 1) {
            switch (source) {
            case InputSource::MonoIn1:
                for (std::size_t frame = 0; frame < numFrames; ++frame) {
                    outBuffer[frame] = interleavedIn[2 * frame];
                }
                return;
            case InputSource::MonoIn2:
                for (std::size_t frame = 0; frame < numFrames; ++frame) {
                    outBuffer[frame] = interleavedIn[2 * frame + 1];
                }
                return;
            case InputSource::StereoIn12:
                for (std::size_t frame = 0; frame < numFrames; ++frame) {
                    const float left = interleavedIn[2 * frame];
                    const float right = interleavedIn[2 * frame + 1];
                    outBuffer[frame] = 0.5F * (left + right);
                }
                return;
            }
        }

        switch (source) {
        case InputSource::MonoIn1:
        case InputSource::MonoIn2:
            for (std::size_t frame = 0; frame < numFrames; ++frame) {
                const std::size_t inputIndex =
                    2 * frame + (source == InputSource::MonoIn2 ? 1U : 0U);
                const float sample = interleavedIn[inputIndex];
                outBuffer[2 * frame] = sample;
                outBuffer[2 * frame + 1] = sample;
            }
            return;

        case InputSource::StereoIn12:
            for (std::size_t frame = 0; frame < numFrames; ++frame) {
                const float left = interleavedIn[2 * frame];
                const float right = interleavedIn[2 * frame + 1];
                outBuffer[2 * frame] = left;
                outBuffer[2 * frame + 1] = right;
            }
            return;
        }
    }
};

} // namespace dsp
