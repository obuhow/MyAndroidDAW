#include "dsp/m5/KeysWetRouting.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace dsp::m5 {
namespace {

bool inRange(float value, float min, float max) noexcept { return value >= min && value <= max; }

bool validStereo(const ReverbParams &p) noexcept {
    return inRange(p.roomSize, 0, 1) && inRange(p.damping, 0, 1) && inRange(p.width, 0, 1) &&
           inRange(p.returnGain, 0, 1.5f);
}

ReverbMode mode(const KeysWetConfig &config) noexcept {
    return effectiveReverbMode(config.reverb, config.styleBypass);
}

} // namespace

bool KeysWetRouting::validateConfig(const KeysWetConfig &cfg, int sampleRate) noexcept {
    const auto &p = cfg.reverb;
    return KeysTailControl::validateConfig(cfg.tail, sampleRate) && validStereo(p.reverb) &&
           validStereo(p.masterReverb) && (mode(cfg) != ReverbMode::Smart || p.reverb.enabled) &&
           inRange(p.wetHpfFreqHz, 20, 1200) && inRange(p.wetLpfFreqHz, 1500, 18000) &&
           inRange(p.preDelayMs, 0, SmartReverb::kMaxPreDelayMs) &&
           inRange(p.duckThresholdDb, -60, 0) && inRange(p.duckRatio, 1, 20) &&
           inRange(p.duckAttackMs, 0.5f, 100) && inRange(p.duckReleaseMs, 10, 1000) &&
           inRange(p.duckMaxReductionDb, -24, 0);
}

double KeysWetRouting::retirementGain(const Generation &g, std::int64_t sample) noexcept {
    if (sample < g.retireSample)
        return 1;
    if (g.releaseFrames <= 0 || sample >= g.retireSample + g.releaseFrames)
        return 0;
    const double phase =
        static_cast<double>(sample - g.retireSample) / static_cast<double>(g.releaseFrames);
    const double gain = 0.5 * (1 + std::cos(std::numbers::pi * phase));
    return gain > kInaudibleWeight ? gain : 0;
}

bool KeysWetRouting::update(std::int64_t sample, const KeysWetConfig *config, int bass,
                            std::optional<Generation> &retired) noexcept {
    if (sample < 0 || sample <= lastUpdate_ || sample > KeysTailControl::kMaxProjectSample ||
        bass < -1 || bass > 127 || !KeysTailControl::supportedRate(sampleRate_) ||
        (config && !validateConfig(*config, sampleRate_)))
        return false;

    const bool replace = config || (bass >= 0 && bassMidiNote_ >= 0 && bass != bassMidiNote_);
    const auto &next = config ? *config : config_;
    if (scheduling_ == Scheduling::Concurrent && replace && mode(next) != ReverbMode::Off) {
        const auto tails =
            static_cast<std::size_t>(std::count_if(retirementEnds_.begin(), retirementEnds_.end(),
                                                   [sample](auto end) { return end > sample; }));
        if (tails + activeStart_.has_value() >= kMaxGenerations)
            return false;
    }

    retired.reset();
    if (replace) {
        if (activeStart_) {
            const auto release =
                std::llround(static_cast<double>(config_.tail.releaseMs) * sampleRate_ / 1000.0);
            retired = Generation{config_, *activeStart_, sample, release};
            if (scheduling_ == Scheduling::Concurrent) {
                const auto slot = std::find_if(retirementEnds_.begin(), retirementEnds_.end(),
                                               [sample](auto end) { return end <= sample; });
                *slot = sample + release;
            }
        }
        activeStart_ =
            mode(next) == ReverbMode::Off ? std::nullopt : std::optional<std::int64_t>{sample};
        config_ = next;
    }
    if (bass != -1)
        bassMidiNote_ = bass;
    lastUpdate_ = sample;
    return true;
}

std::optional<KeysWetRouting::Generation> KeysWetRouting::finish(std::int64_t end) const noexcept {
    if (!activeStart_ || end <= lastUpdate_ || end > KeysTailControl::kMaxProjectSample)
        return std::nullopt;
    return Generation{config_, *activeStart_, end, 0};
}

bool KeysWetRouting::Reverb::prepare(const KeysWetConfig &config, int rate) {
    if (!validateConfig(config, rate))
        return false;
    const auto selected = mode(config);
    if (selected == ReverbMode::Smart) {
        smart_.setParams(config.reverb);
        smart_.prepare(rate);
        smart_.reset();
    } else if (selected == ReverbMode::Stereo) {
        stereo_.setParams(stereoReverbParams(config.reverb));
        stereo_.prepare(rate);
    }
    mode_ = selected;
    return true;
}

void KeysWetRouting::Reverb::process(std::span<float> wet, std::span<const float> key) noexcept {
    if (wet.empty() || wet.size() % 2 || (!key.empty() && key.size() != wet.size()))
        return;
    switch (mode_) {
    case ReverbMode::Smart:
        smart_.processWetStereoInPlace(key.empty() ? nullptr : key.data(), wet.data(),
                                       wet.size() / 2);
        break;
    case ReverbMode::Stereo:
        stereo_.processWetStereoInPlace(wet.data(), wet.size() / 2);
        break;
    case ReverbMode::Off:
        std::fill(wet.begin(), wet.end(), 0.0f);
        break;
    }
}

} // namespace dsp::m5
