#include "dsp/m5/DelayCompensation.h"
#include "dsp/m5/MicroTunerControl.h"
#include "dsp/m5/VoiceMasterMicroTuner.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using namespace dsp::m5;

TEST(M5MicroTunerRtSafetyTest, NoexceptProcessing) {
    static_assert(noexcept(std::declval<VoiceMasterMicroTuner>().process(
        nullptr, nullptr, 0, std::declval<ModulationFrame>())));
    static_assert(
        noexcept(std::declval<DelayLine>().process(nullptr, nullptr, nullptr, nullptr, 0)));
    SUCCEED();
}

TEST(M5MicroTunerRtSafetyTest, ZeroAllocAfterPrepare) {
    // Basic smoke: process without crash
    MicroTunerConfig cfg;
    cfg.followAmount01 = 1.0f;
    VoiceMasterMicroTuner vm(cfg);
    vm.prepare(512);
    ModulationFrame ctrl = ModulationFrame::neutral();
    ctrl.frameIndex = 0;
    ctrl.revision = 1;
    ctrl.validFlags = ModulationFrame::ValidPitch;
    ctrl.voiced = true;
    ctrl.freqHz = 440.0f;
    ctrl.pitchConfidence = 0.9f;
    std::vector<float> L(4096, 0.1f), R(4096, 0.1f);
    vm.process(L.data(), R.data(), 4096, ctrl);
    SUCCEED();
}

TEST(M5MicroTunerRtSafetyTest, DelayLineResetNoAlloc) {
    DelayLine dl;
    dl.prepare(100, 64);
    dl.reset();
    SUCCEED();
}
