#include "dsp/m5/HarmonicContextTimeline.h"

#include <cmath>
#include <limits>
#include <utility>

namespace dsp::m5 {
namespace {

constexpr HarmonicContextFrame kNeutral{};
constexpr auto kKnownFlags = HarmonicContextFrame::ValidActiveNotes |
                             HarmonicContextFrame::ValidBass | HarmonicContextFrame::ValidKey;

bool validFrame(const HarmonicContextFrame &frame, std::int64_t sourceStart,
                std::int64_t sourceEnd) noexcept {
    if ((frame.validFlags & ~kKnownFlags) != 0 ||
        frame.activeNoteCount > frame.activeNotes.size() ||
        ((frame.validFlags & HarmonicContextFrame::ValidActiveNotes) != 0) !=
            (frame.activeNoteCount != 0)) {
        return false;
    }
    if ((frame.validFlags & HarmonicContextFrame::ValidBass) != 0) {
        if (frame.bassMidiNote < 0 || frame.bassMidiNote > 127) {
            return false;
        }
    } else if (frame.bassMidiNote != -1) {
        return false;
    }
    if ((frame.validFlags & HarmonicContextFrame::ValidKey) != 0) {
        if (frame.keyRoot >= 12 || (frame.scale != Scale::Major && frame.scale != Scale::Minor)) {
            return false;
        }
    } else if (frame.scale != Scale::Unknown || frame.keyRoot != 0) {
        return false;
    }
    std::array<bool, 128> seen{};
    for (std::size_t i = 0; i < frame.activeNoteCount; ++i) {
        const auto &note = frame.activeNotes[i];
        if (note.midiNote < 0 || note.midiNote > 127 || seen[note.midiNote] ||
            !std::isfinite(note.confidence) || note.confidence < 0 || note.confidence > 1 ||
            note.startSample < sourceStart || note.startSample > frame.frameIndex ||
            note.endSample <= frame.frameIndex || note.endSample > sourceEnd) {
            return false;
        }
        seen[note.midiNote] = true;
    }
    return true;
}

} // namespace

std::optional<std::size_t> HarmonicContextTimeline::frameCountFor(const Config &config) noexcept {
    if (config.revision == 0 || config.sourceStart < 0 || config.sourceLength < 0 ||
        config.sourceLength > std::numeric_limits<std::int64_t>::max() - config.sourceStart ||
        config.storageBudgetBytes > kStorageBudget) {
        return std::nullopt;
    }
    if (config.sourceLength <= kWindow) {
        return 0u;
    }
    const auto frames = static_cast<std::uint64_t>(1 + (config.sourceLength - kWindow - 1) / kHop);
    if (frames > config.storageBudgetBytes / sizeof(HarmonicContextFrame)) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(frames);
}

HarmonicContextTimeline::HarmonicContextTimeline(const Config &config,
                                                 std::vector<HarmonicContextFrame> frames)
    : config_(config), frames_(std::move(frames)) {}

std::optional<HarmonicContextTimeline>
HarmonicContextTimeline::create(const Config &config, std::vector<HarmonicContextFrame> &&frames) {
    const auto count = frameCountFor(config);
    if (!count || frames.size() != *count ||
        frames.capacity() > config.storageBudgetBytes / sizeof(HarmonicContextFrame)) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < *count; ++i) {
        const auto &frame = frames[i];
        const auto time = config.sourceStart + kWindow + static_cast<std::int64_t>(i) * kHop;
        if (frame.revision != config.revision || frame.frameIndex != time ||
            !validFrame(frame, config.sourceStart, config.sourceStart + config.sourceLength)) {
            return std::nullopt;
        }
    }
    return HarmonicContextTimeline(config, std::move(frames));
}

const HarmonicContextFrame &HarmonicContextTimeline::read(std::int64_t sample,
                                                          std::uint64_t revision) const noexcept {
    if (revision != config_.revision || sample < config_.sourceStart) {
        return kNeutral;
    }
    const auto offset = sample - config_.sourceStart;
    if (offset < kWindow || offset >= config_.sourceLength) {
        return kNeutral;
    }
    const auto index = static_cast<std::size_t>((offset - kWindow) / kHop);
    return index < frames_.size() ? frames_[index] : kNeutral;
}

} // namespace dsp::m5
