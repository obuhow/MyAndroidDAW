#include "dsp/m5/KeysTailRenderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <new>
#include <optional>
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

template <typename Request> Status validateIdentity(const Request &r) noexcept {
    const auto &id = r.identity;
    if (!KeysTailControl::supportedRate(id.sampleRate) || id.keysRevision == 0 ||
        id.settingsRevision == 0 || id.algorithmVersion != RenderedWetIdentity::kAlgorithmVersion ||
        id.startSample < 0 || id.endSample <= id.startSample ||
        id.endSample > KeysTailControl::kMaxProjectSample ||
        !KeysWetRouting::validateConfig(r.initial, id.sampleRate))
        return Status::Failed;
    const bool hasModulation = r.modulation != nullptr || r.modulationProvider != nullptr;
    const bool hasHarmonic = r.harmonic != nullptr || r.harmonicProvider != nullptr;
    if ((id.modulationRevision && !hasModulation) || (id.harmonicRevision && !hasHarmonic))
        return Status::Missing;
    if ((r.modulation &&
         (!r.modulation->valid() || r.modulation->revision() != id.modulationRevision)) ||
        (r.modulationProvider && (r.modulationProvider->identity() != id.modulationRevision)) ||
        (r.harmonic && r.harmonic->config().revision != id.harmonicRevision) ||
        (r.harmonicProvider && r.harmonicProvider->identity() != id.harmonicRevision))
        return Status::Stale;
    return Status::Ready;
}

Status validate(const KeysWetRenderRequest &r) noexcept {
    const auto status = validateIdentity(r);
    if (status == Status::Failed)
        return status;
    const auto &id = r.identity;
    const auto frames = static_cast<std::size_t>(id.endSample - id.startSample);
    if (frames > RenderedWetTimeline::kMaxPcmBytes / kStereoFrameBytes || r.keysSend.size() % 2 ||
        r.duckKey.size() % 2 || r.keysSend.size() / 2 > frames || r.duckKey.size() / 2 > frames)
        return Status::Failed;
    if (r.keysSend.empty() || (id.duckKeyRevision && r.duckKey.empty()) ||
        status == Status::Missing)
        return Status::Missing;
    return !id.duckKeyRevision && !r.duckKey.empty() ? Status::Stale : status;
}

std::int64_t nextHarmonicFrame(const HarmonicContextTimeline *timeline,
                               const HarmonicControlProvider *provider, std::int64_t sample,
                               int rate, std::int64_t end) noexcept {
    if ((!timeline && !provider) || (timeline && !timeline->frameCount()) ||
        (provider && !provider->frameCount()))
        return end;
    const auto analysis = KeysTailControl::analysisSample(sample, rate);
    const auto first = provider ? provider->firstFrameSample()
                                : timeline->config().sourceStart + HarmonicContextTimeline::kWindow;
    const auto count = provider ? provider->frameCount() : timeline->frameCount();
    const auto index =
        analysis < first ? 0 : (analysis - first) / HarmonicContextTimeline::kHop + 1;
    if (static_cast<std::uint64_t>(index) >= count)
        return end;
    return std::min(
        end, KeysTailControl::projectSample(first + index * HarmonicContextTimeline::kHop, rate));
}

template <typename Request, typename Visit>
Status
visitGenerations(const Request &r, PitchRenderCancellation stop, Visit visit,
                 KeysWetRouting::Scheduling scheduling = KeysWetRouting::Scheduling::Concurrent,
                 bool observe = true) {
    const auto &id = r.identity;
    KeysWetRouting routing(id.sampleRate, scheduling);
    auto sample = id.startSample;
    std::size_t change = 0;
    const auto *config = &r.initial;
    while (sample < id.endSample) {
        if (stop.requested())
            return Status::Cancelled;
        int bass = -1;
        if (r.harmonic || r.harmonicProvider) {
            const auto analysis = KeysTailControl::analysisSample(sample, id.sampleRate);
            HarmonicContextFrame frame{};
            InMemoryHarmonicProvider memory(r.harmonic);
            const auto status = r.harmonicProvider
                                    ? r.harmonicProvider->lookupAtSample(analysis, frame)
                                    : memory.lookupAtSample(analysis, frame);
            if (status == M5ControlStatus::Valid)
                bass = frame.bassMidiNote;
        }
        std::optional<Generation> retired;
        if (!routing.update(sample, config, bass, retired))
            return Status::Failed;
        if (retired) {
            if (observe && r.observer != nullptr && r.observer->generationRetired != nullptr)
                r.observer->generationRetired(r.observer->context, *retired);
            const auto status = visit(*retired);
            if (status != Status::Ready)
                return status;
            if (observe && r.observer != nullptr && r.observer->retirementCompleted != nullptr)
                r.observer->retirementCompleted(r.observer->context, *retired);
        }
        const auto harmonic =
            nextHarmonicFrame(r.harmonic, r.harmonicProvider, sample, id.sampleRate, id.endSample);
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
    if (r.observer != nullptr && r.observer->generationCreated != nullptr)
        r.observer->generationCreated(r.observer->context, g);

    Commands commands{{}, g.retireSample - g.startSample};
    bool shift = false;
    if (shapeTail && (r.modulation || r.modulationProvider) && tail.followAmount01 != 0 &&
        tail.maxShiftCents != 0) {
        const bool prepared =
            r.modulationProvider != nullptr
                ? commands.control.prepare(tail, id.sampleRate, r.modulationProvider,
                                           id.modulationRevision)
                : commands.control.prepare(tail, id.sampleRate, r.modulation,
                                           id.modulationRevision);
        if (!prepared)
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
    double energy = 0;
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
            energy +=
                static_cast<double>(left[i]) * left[i] + static_cast<double>(right[i]) * right[i];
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
        if (r.observer != nullptr && r.observer->generationExcited != nullptr)
            r.observer->generationExcited(r.observer->context, g, energy);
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
        for (std::size_t i = 0; i < count; ++i)
            energy += static_cast<double>(left[offset + i]) * left[offset + i] +
                      static_cast<double>(right[offset + i]) * right[offset + i];
        const auto mixed = mixReturn(g, g.startSample + static_cast<std::int64_t>(offset),
                                     left.subspan(offset, count), right.subspan(offset, count),
                                     level, output.subspan(2 * (start + offset), 2 * count));
        if (mixed != Status::Ready)
            return mixed;
    }
    if (r.observer != nullptr && r.observer->generationExcited != nullptr)
        r.observer->generationExcited(r.observer->context, g, energy);
    return Status::Ready;
}

struct WetSource {
    const KeysWetStreamRequest &request;
    const Generation &generation;
    bool shapeTail;
    KeysWetRouting::Reverb reverb;
    BiquadFilter hpf, lpf;
    std::array<float, 2 * kBlockFrames> wet, key;

    WetSource(const KeysWetStreamRequest &r, const Generation &g, bool shape)
        : request(r), generation(g), shapeTail(shape) {}

    static bool read(void *context, std::int64_t first, std::span<float> left,
                     std::span<float> right) {
        auto &s = *static_cast<WetSource *>(context);
        const auto sample = s.generation.startSample + first;
        auto wet = std::span(s.wet).first(2 * left.size());
        const auto active =
            std::clamp<std::int64_t>(s.generation.retireSample - sample, 0, left.size());
        if (active && !s.request.readSend(s.request.context, sample, wet.first(2 * active)))
            return false;
        std::fill(wet.begin() + 2 * active, wet.end(), 0.0f);
        auto key = std::span(s.key).first(s.request.readDuckKey ? wet.size() : 0);
        if (!key.empty() && !s.request.readDuckKey(s.request.context, sample, key))
            return false;
        auto sanitize = [](float &value) {
            if (!std::isfinite(value))
                value = 0.0f;
        };
        std::for_each(wet.begin(), wet.end(), sanitize);
        std::for_each(key.begin(), key.end(), sanitize);
        s.reverb.process(wet, key);
        if (s.shapeTail) {
            s.hpf.processStereoInPlace(wet.data(), left.size());
            s.lpf.processStereoInPlace(wet.data(), left.size());
        }
        for (std::size_t i = 0; i < left.size(); ++i) {
            left[i] = wet[2 * i];
            right[i] = wet[2 * i + 1];
        }
        return true;
    }
};

// Replay is deterministic for a tail config, and sequential generations start in
// nondecreasing order, so one cursor per config avoids replaying from zero.
struct ControlHistory {
    std::optional<KeysTailReturnConfig> config;
    KeysTailControl control;
    std::int64_t sample = 0;
};

Status renderStreamGeneration(const KeysWetStreamRequest &r, const Generation &g,
                              std::size_t partition, ControlHistory &history,
                              PitchRenderCancellation stop) {
    const auto frames = generationEnd(g, r.identity.endSample) - g.startSample;
    const auto &tail = g.config.tail;
    const bool shapeTail = g.config.tailEnabled && !g.config.styleBypass;
    if (r.observer != nullptr && r.observer->generationCreated != nullptr)
        r.observer->generationCreated(r.observer->context, g);
    Commands commands{{}, g.retireSample - g.startSample};
    bool shift = false;
    if (shapeTail && (r.modulation || r.modulationProvider) && tail.followAmount01 != 0 &&
        tail.maxShiftCents != 0) {
        if (history.config != tail || history.sample > g.startSample) {
            history.config.reset();
            if (r.modulationProvider != nullptr) {
                if (!history.control.prepare(tail, r.identity.sampleRate, r.modulationProvider,
                                             r.identity.modulationRevision))
                    return Status::Failed;
            } else if (!history.control.prepare(tail, r.identity.sampleRate, r.modulation,
                                                r.identity.modulationRevision)) {
                return Status::Failed;
            }
            history.config = tail;
            history.sample = 0;
        }
        if (!history.control.advanceTo(g.startSample, stop)) {
            history.config.reset();
            return stop.requested() ? Status::Cancelled : Status::Failed;
        }
        history.sample = g.startSample;
        commands.control = history.control;
        auto probe = commands;
        for (std::int64_t i = 0; i < frames; ++i) {
            if (i % kBlockFrames == 0 && stop.requested())
                return Status::Cancelled;
            if (Commands::read(&probe, i) != 0) {
                shift = true;
                break;
            }
        }
    }
    WetSource source(r, g, shapeTail);
    if (!source.reverb.prepare(g.config, r.identity.sampleRate))
        return Status::Failed;
    source.hpf.configure(BiquadType::HighPass, r.identity.sampleRate, tail.tailHpfHz,
                         0.7071067811865476);
    source.lpf.configure(BiquadType::LowPass, r.identity.sampleRate, tail.tailLpfHz,
                         0.7071067811865476);
    const auto level = shapeTail ? dbToLinear(tail.returnLevelDb) : 1.0;
    const auto trajectory = shift ? PitchShiftKernel::Trajectory{&commands, Commands::read}
                                  : PitchShiftKernel::Trajectory{};
    M5RenderSession render(frames, {&source, WetSource::read}, trajectory);
    std::array<float, kBlockFrames> left, right;
    std::array<float, 2 * kBlockFrames> contribution;
    double energy = 0;
    for (std::int64_t first = 0; first < frames;) {
        const auto count = std::min<std::int64_t>(partition, frames - first);
        const auto l = std::span(left).first(count);
        const auto rr = std::span(right).first(count);
        auto pcm = std::span(contribution).first(2 * count);
        const auto status = render.read(l, rr, stop);
        if (status != M5RenderSession::Status::Complete)
            return status == M5RenderSession::Status::Cancelled ? Status::Cancelled
                                                                : Status::Failed;
        std::fill(pcm.begin(), pcm.end(), 0.0f);
        const auto sample = g.startSample + first;
        const auto mixed = mixReturn(g, sample, l, rr, level, pcm);
        for (std::size_t i = 0; i < pcm.size(); ++i)
            energy += static_cast<double>(pcm[i]) * pcm[i];
        if (mixed != Status::Ready || !r.accumulate(r.context, sample, pcm))
            return Status::Failed;
        first += count;
    }
    if (r.observer != nullptr && r.observer->generationExcited != nullptr)
        r.observer->generationExcited(r.observer->context, g, energy);
    return stop.requested() ? Status::Cancelled : Status::Ready;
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
    const auto preflight = visitGenerations(
        r, stop,
        [&](const Generation &g) {
            const auto count =
                static_cast<std::size_t>(generationEnd(g, id.endSample) - g.startSample);
            const auto &tail = g.config.tail;
            const bool mayShift = g.config.tailEnabled && !g.config.styleBypass &&
                                  (r.modulation || r.modulationProvider) &&
                                  tail.followAmount01 != 0 && tail.maxShiftCents != 0;
            return mayShift && count > scratchBudget / kPitchFrameBytes ? Status::Failed
                                                                        : Status::Ready;
        },
        KeysWetRouting::Scheduling::Concurrent, false);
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

RenderedWetStatus KeysTailRenderer::renderContinuous(const KeysWetStreamRequest &r,
                                                     std::size_t partition,
                                                     PitchRenderCancellation stop) {
    if (stop.requested())
        return Status::Cancelled;
    const auto identityStatus = validateIdentity(r);
    if (identityStatus != Status::Ready)
        return identityStatus;
    if (!r.readSend || (r.identity.duckKeyRevision && !r.readDuckKey))
        return Status::Missing;
    if (!r.identity.duckKeyRevision && r.readDuckKey)
        return Status::Stale;
    if (!r.accumulate || partition == 0 || partition > kBlockFrames)
        return Status::Failed;
    constexpr auto scheduling = KeysWetRouting::Scheduling::Sequential;
    const auto status = visitGenerations(
        r, stop, [](const Generation &) { return Status::Ready; }, scheduling, false);
    if (status != Status::Ready)
        return status;
    try {
        ControlHistory history;
        const auto rendered = visitGenerations(
            r, stop,
            [&](const Generation &g) {
                return renderStreamGeneration(r, g, partition, history, stop);
            },
            scheduling);
        return rendered == Status::Ready && stop.requested() ? Status::Cancelled : rendered;
    } catch (const std::bad_alloc &) {
        return Status::Failed;
    }
}

} // namespace dsp::m5
