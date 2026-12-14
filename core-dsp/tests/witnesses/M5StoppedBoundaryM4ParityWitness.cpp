#include "AudioEngine.h"

#include <oboe/AudioStreamBuilder.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>

// Feed the same caller-provided stereo 48 kHz WAV to both independently built
// engines. The fixture must have at least 24,000 frames.
int main(int argc, char **argv) {
    if (argc != 2)
        return 2;

    constexpr int kBlock = 256;
    for (int mode = 0; mode < 3; ++mode) {
        auto engine = std::make_unique<daw::AudioEngine>();
        const auto clip = daw::AudioEngine::decodeClip(argv[1]);
        if (!clip || clip->totalFrames < 24000)
            return 2;

        constexpr std::array roles{dsp::TrackRole::Vocal, dsp::TrackRole::Keys,
                                   dsp::TrackRole::Bass, dsp::TrackRole::Other};
        for (std::size_t track = 0; track < roles.size(); ++track) {
            if (!engine->addPreparedClip(track, track + 1, clip, 120 * track, 731 * track,
                                         20000 - 253 * track))
                return 2;
            engine->setTrackRole(track, roles[track]);
            engine->setTrackMixParams(track, 0.45F + 0.16F * track, -0.45F + 0.25F * track, false,
                                      false);
            engine->setTrackReverbSend(track, 0.25F + 0.1F * track);
        }
        engine->setTrackEqParams(3, {.enabled = true, .lowGainDb = 3.0F, .highGainDb = -2.0F});
        engine->setMasterGain(1.1F);
        engine->setMasterLimiterParams({.enabled = true});
        dsp::ReverbParams reverb{};
        reverb.enabled = mode != 0;
        reverb.returnGain = 0.5F;
        engine->setMasterReverbParams(reverb);
        constexpr std::array<float, 8> vocalEq{1000, 1, -20, 2, 10, 100, -6, 1};
        constexpr std::array<float, 8> carve{400, 1, -20, 2, 10, 100, -6, 1};
        constexpr std::array<float, 11> smart{500, 6000, 25, -20, 3, 5, 150, 1.8F, .3F, -12, 0};
        if (!engine->applyStylePreset(vocalEq, carve, smart, true, true, 1, mode == 2))
            return 2;

        engine->setPlayheadFrames(73);
        if (!engine->startTransport())
            return 2;
        std::array<float, 2 * kBlock> output{};
        for (int block = 0; block < 160; ++block) {
            engine->setTrackMixParams(0, 0.45F, -0.45F, block >= 20 && block < 32, false);
            engine->setTrackMixParams(3, 0.93F, 0.30F, false, block >= 36 && block < 45);
            engine->setStyleIntensity(block < 30 ? 1.0F : block < 65 ? 2.0F : 0.0F);
            engine->setStyleBypass(block >= 52 && block < 60);
            oboe::AudioStreamBuilder::output->process(output.data(), kBlock);
            if (std::fwrite(output.data(), sizeof(float), output.size(), stdout) != output.size())
                return 2;
        }
        engine->stopTransport();
    }
}
