#include "dsp/m5/KeysTailRenderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <new>
#include <utility>

namespace dsp::m5 {
namespace {

using Status = RenderedWetStatus;
using Generation = KeysWetRouting::Generation;
constexpr std::size_t kBlockFrames = 4096;
// Fixed allocations: T2 kernel < 1 MiB of DSP payload, one prepared reverb
// < 256 KiB, and two 32 KiB block buffers. Allow 4 MiB for all fixed workspace.
constexpr std::size_t kFixedWorkingBytes = 4u * 1024u * 1024u;
constexpr std::size_t kStereoFrameBytes = 2 * sizeof(float);
constexpr std::size_t kPitchFrameBytes = 4 * sizeof(float);

Status validate(const KeysWetRenderRequest &r) noexcept {
    const auto &id = r.identity;
    if (!KeysTailControl::supportedRate(id.sampleRate) || id.keysRevision == 0 ||
        id.settingsRevision == 0 || id.algorithmVersion != RenderedWetIdentity::kAlgorithmVersion ||
        id.startSample < 0 || id.endSample <= id.startSample ||
        id.endSample > KeysTailControl::kMaxProjectSample ||
        !KeysWetRouting::validateConfig(r.initial, id.sampleRate))
        return Status::Failed;
    const auto frames = static_cast<std::size_t>(id.endSample - id.startSample);
    if (frames > RenderedWetTimeline::kMaxPcmBytes / kStereoFrameBytes || r.keysSend.size() % 2 ||
        r.duckKey.size() % 2 || r.keysSend.size() / 2 > frames || r.duckKey.size() / 2 > frames)
        return Status::Failed;
    if (r.keysSend.empty() || (id.duckKeyRevision && r.duckKey.empty()) ||
        (id.modulationRevision && !r.modulation) || (id.harmonicRevision && !r.harmonic))
        return Status::Missing;
    if ((!id.duckKeyRevision && !r.duckKey.empty()) ||
        (r.modulation &&
         (!r.modulation->valid() || r.modulation->revision() != id.modulationRevision)) ||
        (r.harmonic && r.harmonic->config().revision != id.harmonicRevision))
        return Status::Stale;
    return Status::Ready;
}

std::int64_t nextHarmonicFrame(const HarmonicContextTimeline *timeline, std::int64_t sample,
                               int rate, std::int64_t end) noexcept {
    if (!timeline || !timeline->frameCount())
        return end;
    const auto analysis = KeysTailControl::analysisSample(sample, rate);
    const auto first = timeline->config().sourceStart + HarmonicContextTimeline::kWindow;
    const auto index =
        analysis < first ? 0 : (analysis - first) / HarmonicContextTimeline::kHop + 1;
    if (static_cast<std::uint64_t>(index) >= timeline->frameCount())
        return end;
    return std::min(
        end, KeysTailControl::projectSample(first + index * HarmonicContextTimeline::kHop, rate));
}

template <typename Visit>
Status visitGenerations(const KeysWetRenderRequest &r, PitchRenderCancellation stop, Visit visit) {
    const auto &id = r.identity;
    KeysWetRouting routing(id.sampleRate);
    auto sample = id.startSample;
    std::size_t change = 0;
    const auto *config = &r.initial;
    while (sample < id.endSample) {
        if (stop.requested())
            return Status::Cancelled;
        int bass = -1;
        if (r.harmonic) {
            const auto analysis = KeysTailControl::analysisSample(sample, id.sampleRate);
            const auto &frame = r.harmonic->read(analysis, id.harmonicRevision);
            bass = frame.bassMidiNote; // The accepted timeline enforces -1 for absent bass.
        }
        std::optional<Generation> retired;
        if (!routing.update(sample, config, bass, retired))
            return Status::Failed;
        if (retired) {
            const auto status = visit(*retired);
            if (status != Status::Ready)
                return status;
        }
        const auto harmonic = nextHarmonicFrame(r.harmonic, sample, id.sampleRate, id.endSample);
        config = nullptr;
        if (change == r.changes.size() || r.changes[change].sample > harmonic) {
            sample = harmonic;
        } else {
            const auto &event = r.changes[change++];
            if (event.sample <= sample || event.sample >= id.endSample)
                return Status::Failed;
            sample = event.sample;
            config = &event.config;
        }
    }
    if (change != r.changes.size())
        return Status::Failed;
    if (const auto active = routing.finish(id.endSample))
        return visit(*active);
    return Status::Ready;
}

std::int64_t generationEnd(const Generation &g, std::int64_t renderEnd) noexcept {
    return std::min(renderEnd, g.retireSample + g.releaseFrames);
}

struct Commands {
    KeysTailControl control;
    std::int64_t activeFrames;

    static double read(void *context, std::int64_t frame) noexcept {
        auto &commands = *static_cast<Commands *>(context);
        // The incoming bass/style can never retune the old wet tail.
        return frame < commands.activeFrames ? commands.control.tick()
                                             : commands.control.currentCents();
    }
};

void copyPadded(std::span<const float> src, std::size_t frame, std::span<float> dst) noexcept {
    for (std::size_t i = 0; i < dst.size(); ++i) {
        const auto offset = 2 * frame + i;
        dst[i] = offset < src.size() && std::isfinite(src[offset]) ? src[offset] : 0.0f;
    }
}

Status mixReturn(const Generation &g, std::int64_t first, std::span<const float> left,
                 std::span<const float> right, double level, std::span<float> output) noexcept {
    for (std::size_t i = 0; i < left.size(); ++i) {
        const double gain =
            level * KeysWetRouting::retirementGain(g, first + static_cast<std::int64_t>(i));
        output[2 * i] += static_cast<float>(left[i] * gain);
        output[2 * i + 1] += static_cast<float>(right[i] * gain);
        if (!std::isfinite(output[2 * i]) || !std::isfinite(output[2 * i + 1]))
            return Status::Failed;
    }
    return Status::Ready;
}

Status renderGeneration(const KeysWetRenderRequest &r, const Generation &g,
                        PitchRenderCancellation stop, std::span<float> output) {
    const auto &id = r.identity;
    const auto frames = static_cast<std::size_t>(generationEnd(g, id.endSample) - g.startSample);
    const auto start = static_cast<std::size_t>(g.startSample - id.startSample);
    const auto &tail = g.config.tail;
    const bool shapeTail = g.config.tailEnabled && !g.config.styleBypass;

    Commands commands{{}, g.retireSample - g.startSample};
    bool shift = false;
    if (shapeTail && r.modulation && tail.followAmount01 != 0 && tail.maxShiftCents != 0) {
        if (!commands.control.prepare(tail, id.sampleRate, r.modulation, id.modulationRevision))
            return Status::Failed;
        if (!commands.control.advanceTo(g.startSample, stop))
            return stop.requested() ? Status::Cancelled : Status::Failed;
        // Zero-command renders use the exact neutral path.
        auto probe = commands;
        for (std::size_t i = 0; i < frames; ++i) {
            if (i % kBlockFrames == 0 && stop.requested())
                return Status::Cancelled;
            if (Commands::read(&probe, static_cast<std::int64_t>(i)) != 0) {
                shift = true;
                break;
            }
        }
    }

    KeysWetRouting::Reverb reverb;
    if (!reverb.prepare(g.config, id.sampleRate))
        return Status::Failed;
    BiquadFilter hpf, lpf;
    hpf.configure(BiquadType::HighPass, id.sampleRate, tail.tailHpfHz, 0.7071067811865476);
    lpf.configure(BiquadType::LowPass, id.sampleRate, tail.tailLpfHz, 0.7071067811865476);
    const double level = shapeTail ? dbToLinear(tail.returnLevelDb) : 1.0;
    std::array<float, 2 * kBlockFrames> wet, key;
    std::array<float, kBlockFrames> blockLeft, blockRight;
    std::vector<float> work(shift ? 4 * frames : 0);
    for (std::size_t offset = 0; offset < frames; offset += kBlockFrames) {
        if (stop.requested())
            return Status::Cancelled;
        const auto count = std::min(kBlockFrames, frames - offset);
        auto block = std::span(wet).first(2 * count);
        auto detector = std::span(key).first(r.duckKey.empty() ? 0 : 2 * count);
        copyPadded(r.keysSend, start + offset, block);
        const auto active = static_cast<std::size_t>(commands.activeFrames);
        if (offset + count > active)
            std::fill(block.begin() + 2 * (std::max(offset, active) - offset), block.end(), 0.0f);
        copyPadded(r.duckKey, start + offset, detector);
        reverb.process(block, detector);
        if (shapeTail) {
            hpf.processStereoInPlace(block.data(), count);
            lpf.processStereoInPlace(block.data(), count);
        }
        auto *left = shift ? work.data() + offset : blockLeft.data();
        auto *right = shift ? work.data() + frames + offset : blockRight.data();
        for (std::size_t i = 0; i < count; ++i) {
            left[i] = block[2 * i];
            right[i] = block[2 * i + 1];
        }
        if (!shift) {
            const auto status =
                mixReturn(g, g.startSample + static_cast<std::int64_t>(offset), {left, count},
                          {right, count}, level, output.subspan(2 * (start + offset), 2 * count));
            if (status != Status::Ready)
                return status;
        }
    }
    if (!shift)
        return Status::Ready;

    auto left = std::span(work).subspan(2 * frames, frames);
    auto right = std::span(work).subspan(3 * frames, frames);
    const auto status = PitchShiftKernel::render(
        {{work.data(), frames}, {work.data() + frames, frames}, left, right},
        {&commands, Commands::read}, stop);
    if (status != PitchRenderStatus::Complete)
        return status == PitchRenderStatus::Cancelled ? Status::Cancelled : Status::Failed;
    for (std::size_t offset = 0; offset < frames; offset += kBlockFrames) {
        if (stop.requested())
            return Status::Cancelled;
        const auto count = std::min(kBlockFrames, frames - offset);
        const auto mixed = mixReturn(g, g.startSample + static_cast<std::int64_t>(offset),
                                     left.subspan(offset, count), right.subspan(offset, count),
                                     level, output.subspan(2 * (start + offset), 2 * count));
        if (mixed != Status::Ready)
            return mixed;
    }
    return Status::Ready;
}

} // namespace

KeysWetRenderResult KeysTailRenderer::render(const KeysWetRenderRequest &r,
                                             PitchRenderCancellation stop) {
    if (stop.requested())
        return {Status::Cancelled, {}};
    if (const auto status = validate(r); status != Status::Ready)
        return {status, {}};
    const auto &id = r.identity;
    const auto frames = static_cast<std::size_t>(id.endSample - id.startSample);
    const auto scratchBudget = kMaxWorkingBytes - frames * kStereoFrameBytes - kFixedWorkingBytes;
    const auto preflight = visitGenerations(r, stop, [&](const Generation &g) {
        const auto count = static_cast<std::size_t>(generationEnd(g, id.endSample) - g.startSample);
        const auto &tail = g.config.tail;
        const bool mayShift = g.config.tailEnabled && !g.config.styleBypass && r.modulation &&
                              tail.followAmount01 != 0 && tail.maxShiftCents != 0;
        return mayShift && count > scratchBudget / kPitchFrameBytes ? Status::Failed
                                                                    : Status::Ready;
    });
    if (preflight != Status::Ready)
        return {preflight, {}};
    try {
        std::vector<float> output(2 * frames);
        const auto status = visitGenerations(
            r, stop, [&](const Generation &g) { return renderGeneration(r, g, stop, output); });
        if (status != Status::Ready)
            return {status, {}};
        if (stop.requested())
            return {Status::Cancelled, {}};
        return {Status::Ready, std::unique_ptr<const RenderedWetTimeline>(
                                   new RenderedWetTimeline(id, std::move(output)))};
    } catch (const std::bad_alloc &) {
        return {Status::Failed, {}};
    }
}

} // namespace dsp::m5
