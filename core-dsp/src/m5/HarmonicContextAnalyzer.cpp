#include "dsp/m5/HarmonicContextAnalyzer.h"

#include "dsp/PitchTracker.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <memory>
#include <numbers>
#include <numeric>
#include <utility>
#include <vector>

namespace dsp::m5 {
namespace {

constexpr int kWindow = HarmonicContextTimeline::kWindow;
constexpr int kHop = HarmonicContextTimeline::kHop;
constexpr int kRate = HarmonicContextTimeline::kSampleRate;
constexpr int kFft = 32768;
constexpr double kBinHz = static_cast<double>(kRate) / kFft;
constexpr double kHannFirstNullHz = 2.0 * kRate / (kWindow - 1);
constexpr int kFirstBin = 41;
constexpr int kLastBin = 9557;
constexpr int kFirstNote = 36;
constexpr int kNoteCount = 61;
constexpr int kMaxPeaks = 256;
constexpr int kMissing = -1;
constexpr int kPersistence = 3;
constexpr std::array<double, 6> kHarmonicWeights{1, .65, .5, .4, .3, .25};

double midiHz(double midi) { return 440.0 * std::exp2((midi - 69.0) / 12.0); }

float sanitized(float x) { return std::isfinite(x) ? x : 0.0f; }

struct Peak {
    double hz;
    double amplitude;
};

struct Candidate {
    std::array<int, kHarmonicWeights.size()> peaks{kMissing, kMissing, kMissing,
                                                   kMissing, kMissing, kMissing};
    double hz = 0;
    double score = 0;
    double detuning = 0;
    float confidence = 0;
    int note = -1;

    bool direct() const { return peaks[0] != kMissing; }
};

struct NotePersistence {
    std::int64_t onset = 0;
    float confidence = 0;
    int hits = 0;
    int misses = 0;
    bool held = false;

    void observe(float observed, std::int64_t time) {
        if (observed > 0) {
            misses = 0;
            if (!held && ++hits == kPersistence) {
                onset = time;
                held = true;
            }
            confidence = observed;
        } else {
            hits = 0;
            if (held && ++misses == kPersistence) {
                held = false;
            }
        }
    }
};

class KeysAnalysis {
  public:
    KeysAnalysis();
    void process(std::span<const float> keys, HarmonicContextFrame &frame, std::int64_t end);

  private:
    bool transform(std::span<const float> keys);
    bool findPeaks();
    Candidate candidate(int note, double hz, double nominal, double minHz, double maxHz) const;
    std::optional<std::array<float, kNoteCount>> detect() const;
    double amplitude(int peak) const { return peak == kMissing ? 0.0 : peaks_[peak].amplitude; }
    bool credibleMissing(const Candidate &candidate,
                         const std::array<bool, kMaxPeaks> &claimed) const;

    std::array<double, kWindow> window_{};
    std::array<int, kFft> reversed_{};
    std::array<std::complex<double>, kFft / 2> twiddles_{};
    std::array<std::complex<double>, kFft> spectrum_{};
    std::array<double, kFft / 2 + 1> levels_{};
    std::array<double, kLastBin - kFirstBin + 1> median_{};
    std::array<Peak, kMaxPeaks> peaks_{};
    std::array<NotePersistence, kNoteCount> persistence_{};
    double normalization_ = 0;
    double floor_ = 0;
    int peakCount_ = 0;
};

KeysAnalysis::KeysAnalysis() {
    for (int i = 0; i < kWindow; ++i) {
        window_[i] = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / (kWindow - 1));
    }
    normalization_ = 2.0 / std::accumulate(window_.begin(), window_.end(), 0.0);
    for (int i = 1; i < kFft; ++i) {
        reversed_[i] = (reversed_[i / 2] / 2) + ((i % 2) * (kFft / 2));
    }
    for (int i = 0; i < kFft / 2; ++i) {
        twiddles_[i] = std::polar(1.0, -2 * std::numbers::pi * i / kFft);
    }
}

bool KeysAnalysis::transform(std::span<const float> keys) {
    const double sum = std::accumulate(keys.begin(), keys.end(), 0.0,
                                       [](double a, float b) { return a + sanitized(b); });
    const double mean = sum / kWindow;
    double power = 0;
    spectrum_.fill({});
    for (int i = 0; i < kWindow; ++i) {
        const double sample = static_cast<double>(sanitized(keys[i])) - mean;
        power += sample * sample;
        spectrum_[reversed_[i]] = sample * window_[i];
    }
    if (power < kWindow * 1e-6) {
        return false;
    }
    for (int length = 2; length <= kFft; length *= 2) {
        const int half = length / 2;
        const int stride = kFft / length;
        for (int start = 0; start < kFft; start += length) {
            for (int i = 0; i < half; ++i) {
                auto &left = spectrum_[start + i];
                auto &right = spectrum_[start + half + i];
                const auto rotated = right * twiddles_[i * stride];
                right = left - rotated;
                left += rotated;
            }
        }
    }
    for (int i = 1; i < kFft / 2; ++i) {
        levels_[i] = std::abs(spectrum_[i]) * normalization_;
    }
    return true;
}

bool KeysAnalysis::findPeaks() {
    const double maximum = *std::max_element(levels_.begin() + 1, levels_.end() - 1);
    std::copy_n(levels_.begin() + kFirstBin, median_.size(), median_.begin());
    const auto middle = median_.begin() + median_.size() / 2;
    std::nth_element(median_.begin(), middle, median_.end());
    floor_ = std::max({0.0015, 0.015 * maximum, 8 * *middle});
    peakCount_ = 0;
    for (int i = kFirstBin; i <= kLastBin; ++i) {
        if (levels_[i] <= levels_[i - 1] || levels_[i] < levels_[i + 1]) {
            continue;
        }
        const double left = std::log(std::max(levels_[i - 1], 1e-20));
        const double center = std::log(std::max(levels_[i], 1e-20));
        const double right = std::log(std::max(levels_[i + 1], 1e-20));
        const double curvature = left - 2 * center + right;
        const double offset =
            curvature < 0 ? std::clamp((left - right) / (2 * curvature), -.5, .5) : 0;
        const double interpolated = std::exp(center - (left - right) * offset / 4);
        if (interpolated < floor_) {
            continue;
        }
        if (peakCount_ == kMaxPeaks) {
            return false;
        }
        peaks_[peakCount_++] = {(i + offset) * kBinHz, interpolated};
    }
    // Two maxima inside the same Hann main-lobe radius are not independent
    // spectral lines. Treat a split lobe as ambiguous instead of interpreting
    // both shifted maxima as credible notes.
    std::array<bool, kMaxPeaks> ambiguous{};
    for (int i = 1; i < peakCount_; ++i) {
        if (peaks_[i].hz - peaks_[i - 1].hz < kHannFirstNullHz) {
            ambiguous[i] = true;
            ambiguous[i - 1] = true;
        }
    }
    int resolved = 0;
    for (int i = 0; i < peakCount_; ++i) {
        if (!ambiguous[i]) {
            peaks_[resolved++] = peaks_[i];
        }
    }
    peakCount_ = resolved;
    std::sort(peaks_.begin(), peaks_.begin() + peakCount_, [](const Peak &a, const Peak &b) {
        return a.amplitude != b.amplitude ? a.amplitude > b.amplitude : a.hz < b.hz;
    });
    return true;
}

bool KeysAnalysis::credibleMissing(const Candidate &candidate,
                                   const std::array<bool, kMaxPeaks> &claimed) const {
    int partials = 0;
    double score = 0;
    for (std::size_t h = 1; h < kHarmonicWeights.size(); ++h) {
        const int id = candidate.peaks[h];
        const double magnitude = id != kMissing && !claimed[id] ? amplitude(id) : 0;
        if (h < 3 && magnitude < 2 * floor_) {
            return false;
        }
        partials += magnitude >= 2 * floor_;
        score += kHarmonicWeights[h] * magnitude;
    }
    return partials >= 3 && score >= 6 * floor_;
}

Candidate KeysAnalysis::candidate(int note, double hz, double nominal, double minHz,
                                  double maxHz) const {
    Candidate result{};
    result.note = note;
    result.hz = hz;
    result.detuning = std::abs(std::log2(hz / nominal));
    for (std::size_t h = 0; h < kHarmonicWeights.size(); ++h) {
        const double target = hz * (h + 1);
        const double tolerance = std::max(2.0, 0.008 * target);
        for (int i = 0; i < peakCount_; ++i) {
            const auto &peak = peaks_[i];
            if (std::abs(peak.hz - target) <= tolerance &&
                (h != 0 || (peak.hz >= minHz && peak.hz <= maxHz))) {
                result.peaks[h] = i;
                result.score += kHarmonicWeights[h] * peak.amplitude;
                break;
            }
        }
    }
    if (result.direct() || credibleMissing(result, {})) {
        const double scale = result.direct() ? 1.0 : 0.8;
        result.confidence =
            static_cast<float>(scale * std::clamp(result.score / (8 * floor_), 0.0, 1.0));
    }
    return result;
}

std::optional<std::array<float, kNoteCount>> KeysAnalysis::detect() const {
    std::array<Candidate, kNoteCount> candidates{};
    int count = 0;
    const double detuneRatio = std::exp2(0.35 / 12);
    for (int note = kFirstNote; note < kFirstNote + kNoteCount; ++note) {
        const double nominal = midiHz(note);
        const double lo = nominal / detuneRatio;
        const double hi = nominal * detuneRatio;
        Candidate best{};
        for (int i = 0; i < peakCount_; ++i) {
            for (int h = 1; h <= static_cast<int>(kHarmonicWeights.size()); ++h) {
                const double seed = peaks_[i].hz / h;
                if (seed < lo || seed > hi) {
                    continue;
                }
                const auto next = candidate(note, seed, nominal, lo, hi);
                if (next.confidence >= 0.5f &&
                    (next.score > best.score ||
                     (next.score == best.score &&
                      (next.detuning < best.detuning ||
                       (next.detuning == best.detuning && next.hz < best.hz))))) {
                    best = next;
                }
            }
        }
        if (best.confidence >= 0.5f) {
            candidates[count++] = best;
        }
    }
    std::sort(candidates.begin(), candidates.begin() + count,
              [](const Candidate &a, const Candidate &b) {
                  if (a.score != b.score) {
                      return a.score > b.score;
                  }
                  return a.direct() != b.direct() ? a.direct() : a.note < b.note;
              });

    std::array<float, kNoteCount> found{};
    std::array<bool, kMaxPeaks> claimed{};
    std::array<bool, kNoteCount> chosen{};
    std::size_t selected = 0;
    for (int i = 0; i < count; ++i) {
        if (chosen[i]) {
            continue;
        }
        int index = i;
        const auto &original = candidates[i];
        if (original.direct()) {
            for (int j = i + 1; j < count; ++j) {
                const auto &lower = candidates[j];
                if (chosen[j] || lower.direct() || lower.note >= original.note ||
                    std::find(lower.peaks.begin(), lower.peaks.end(), original.peaks[0]) ==
                        lower.peaks.end() ||
                    !credibleMissing(lower, claimed)) {
                    continue;
                }
                int independent = 0;
                for (std::size_t h = 1; h < original.peaks.size(); ++h) {
                    const int id = original.peaks[h];
                    independent +=
                        id != kMissing && !claimed[id] && amplitude(id) >= 2 * floor_ &&
                        std::find(lower.peaks.begin(), lower.peaks.end(), id) == lower.peaks.end();
                }
                if (independent < 2) {
                    index = j;
                    // Visit the displaced candidate after the missing fundamental claims peaks.
                    --i;
                    break;
                }
            }
        }
        const auto &current = candidates[index];
        if (current.direct() && claimed[current.peaks[0]]) {
            int independent = 0;
            for (std::size_t h = 1; h < current.peaks.size(); ++h) {
                const int id = current.peaks[h];
                independent += id != kMissing && !claimed[id] && amplitude(id) >= 2 * floor_;
            }
            if (independent < 2) {
                continue;
            }
        }
        if (!current.direct() && !credibleMissing(current, claimed)) {
            continue;
        }
        chosen[index] = true;
        if (++selected > HarmonicContextFrame::kMaxNotes) {
            return std::nullopt;
        }
        found[current.note - kFirstNote] = current.confidence;
        for (int peak : current.peaks) {
            if (peak != kMissing) {
                claimed[peak] = true;
            }
        }
    }
    return found;
}

void KeysAnalysis::process(std::span<const float> keys, HarmonicContextFrame &frame,
                           std::int64_t end) {
    const auto found = transform(keys) ? (findPeaks() ? detect() : std::nullopt)
                                       : std::optional{std::array<float, kNoteCount>{}};
    for (int i = 0; i < kNoteCount; ++i) {
        persistence_[i].observe(found ? (*found)[i] : 0.0f, frame.frameIndex);
    }
    if (!found) {
        return;
    }
    for (int i = 0; i < kNoteCount; ++i) {
        const auto &note = persistence_[i];
        if (note.held) {
            if (frame.activeNoteCount == frame.activeNotes.size()) {
                frame.activeNoteCount = 0;
                frame.activeNotes = {};
                return;
            }
            frame.activeNotes[frame.activeNoteCount++] = {i + kFirstNote, note.confidence,
                                                          note.onset, end};
        }
    }
    if (frame.activeNoteCount != 0) {
        frame.validFlags |= HarmonicContextFrame::ValidActiveNotes;
    }
}

class BassAnalysis {
  public:
    BassAnalysis()
        : tracker_({PitchTracker::Algorithm::MPM, kRate, kWindow, kHop,
                    static_cast<float>(midiHz(27.5)), static_cast<float>(midiHz(60.5)), .8f, 1e-3f,
                    false}) {}

    void process(std::span<const float> next, HarmonicContextFrame &frame) {
        std::transform(next.begin(), next.end(), scratch_.begin(), sanitized);
        PitchTracker::Result result{};
        const bool updated =
            tracker_.processBlock(scratch_.data(), static_cast<int>(next.size()), result);
        if (updated && result.voiced && result.confidence >= .8f &&
            std::isfinite(result.confidence) && std::isfinite(result.freqHz) &&
            result.midiNote >= 28 && result.midiNote <= 60) {
            if (result.midiNote != candidate_) {
                candidate_ = result.midiNote;
                consecutive_ = 0;
                held_ = -1;
            }
            missed_ = 0;
            if (consecutive_ < kPersistence && ++consecutive_ == kPersistence) {
                held_ = candidate_;
            }
        } else {
            consecutive_ = 0;
            if (held_ >= 0 && ++missed_ == kPersistence) {
                held_ = -1;
            }
        }
        if (held_ >= 0) {
            frame.bassMidiNote = held_;
            frame.validFlags |= HarmonicContextFrame::ValidBass;
        }
    }

  private:
    PitchTracker tracker_;
    std::array<float, kHop> scratch_{};
    int candidate_ = -1;
    int held_ = -1;
    int consecutive_ = 0;
    int missed_ = 0;
};

} // namespace

struct HarmonicContextAnalyzer::IncrementalSession::Impl {
    Config config;
    std::int64_t sourceLength = 0;
    std::int64_t nextInput = 0;
    std::int64_t windowStart = 0;
    std::size_t count = 0;
    std::vector<float> keys;
    std::vector<float> bass;
    std::array<float, kHop> bassBlock{};
    std::size_t bassBlockCount = 0;
    bool bassPresent = false;
    HarmonicContextFrame bassScratch{};
    std::unique_ptr<KeysAnalysis> analyzer;
    std::optional<BassAnalysis> bassAnalyzer;
    bool prepared = false;
    bool failed = false;

    explicit Impl(const Config &cfg) : config(cfg) {
        keys.resize(kWindow);
        bass.resize(kWindow);
    }
};

HarmonicContextAnalyzer::IncrementalSession::IncrementalSession(const Config &config)
    : impl_(std::make_unique<Impl>(config)) {}

HarmonicContextAnalyzer::IncrementalSession::~IncrementalSession() = default;
HarmonicContextAnalyzer::IncrementalSession::IncrementalSession(IncrementalSession &&) noexcept =
    default;
HarmonicContextAnalyzer::IncrementalSession &
HarmonicContextAnalyzer::IncrementalSession::operator=(IncrementalSession &&) noexcept = default;

bool HarmonicContextAnalyzer::IncrementalSession::prepare(std::int64_t sourceLength) {
    if (!impl_ || impl_->config.revision == 0 || impl_->config.sourceStart < 0 ||
        sourceLength < 0 || impl_->config.sampleRate != kRate)
        return false;
    impl_->sourceLength = sourceLength;
    impl_->nextInput = impl_->config.sourceStart;
    impl_->windowStart = impl_->config.sourceStart;
    impl_->count = 0;
    impl_->bassBlockCount = 0;
    impl_->bassPresent = false;
    impl_->analyzer = std::make_unique<KeysAnalysis>();
    if (impl_->config.scale != Scale::Unknown &&
        (impl_->config.keyRoot < 0 || impl_->config.keyRoot > 11))
        return false;
    impl_->bassAnalyzer.reset();
    impl_->prepared = true;
    impl_->failed = false;
    return true;
}

bool HarmonicContextAnalyzer::IncrementalSession::consume(std::int64_t absoluteStart,
                                                          std::span<const float> keys,
                                                          std::span<const float> bass,
                                                          void *context, FrameSink sink) {
    if (!impl_ || !impl_->prepared || impl_->failed || sink == nullptr ||
        absoluteStart != impl_->nextInput || (keys.size() != bass.size() && !bass.empty()))
        return false;
    if (absoluteStart - impl_->config.sourceStart + static_cast<std::int64_t>(keys.size()) >
        impl_->sourceLength)
        return false;
    if (!bass.empty() && !impl_->bassAnalyzer)
        impl_->bassAnalyzer.emplace();
    if (impl_->nextInput != impl_->config.sourceStart && impl_->bassPresent != !bass.empty())
        return false;
    if (!bass.empty())
        impl_->bassPresent = true;
    const auto window = static_cast<std::size_t>(kWindow);
    const auto hop = static_cast<std::size_t>(kHop);
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (impl_->count == window) {
            std::move(impl_->keys.begin() + hop, impl_->keys.end(), impl_->keys.begin());
            if (!bass.empty())
                std::move(impl_->bass.begin() + hop, impl_->bass.end(), impl_->bass.begin());
            impl_->count -= hop;
            impl_->windowStart += kHop;
        }
        impl_->keys[impl_->count] = sanitized(keys[i]);
        if (!bass.empty())
            impl_->bass[impl_->count] = sanitized(bass[i]);
        if (impl_->bassAnalyzer) {
            impl_->bassBlock[impl_->bassBlockCount++] = impl_->bass[impl_->count];
            if (impl_->bassBlockCount == static_cast<std::size_t>(kHop)) {
                impl_->bassAnalyzer->process(impl_->bassBlock, impl_->bassScratch);
                impl_->bassBlockCount = 0;
            }
        }
        ++impl_->count;
        if (impl_->count != window)
            continue;
        if (impl_->windowStart + static_cast<std::int64_t>(kWindow) >=
            impl_->config.sourceStart + impl_->sourceLength)
            continue;
        HarmonicContextFrame frame{};
        frame.revision = impl_->config.revision;
        frame.frameIndex = impl_->windowStart + kWindow;
        const auto end = impl_->config.sourceStart +
                         std::min<std::int64_t>(impl_->sourceLength,
                                                (impl_->windowStart - impl_->config.sourceStart) +
                                                    static_cast<std::int64_t>(kWindow + hop));
        impl_->analyzer->process(impl_->keys, frame, end);
        // BassAnalysis has already consumed the complete hop ending at this
        // frame. Its state is intentionally not reset at input boundaries.
        if (impl_->bassAnalyzer &&
            (impl_->bassScratch.validFlags & HarmonicContextFrame::ValidBass) != 0) {
            frame.bassMidiNote = impl_->bassScratch.bassMidiNote;
            frame.validFlags |= HarmonicContextFrame::ValidBass;
        }
        if (impl_->config.scale != Scale::Unknown) {
            frame.keyRoot = static_cast<std::uint8_t>(impl_->config.keyRoot);
            frame.scale = impl_->config.scale;
            frame.validFlags |= HarmonicContextFrame::ValidKey;
        }
        if (!sink(context, frame))
            return impl_->failed = true;
    }
    impl_->nextInput = absoluteStart + static_cast<std::int64_t>(keys.size());
    return true;
}

bool HarmonicContextAnalyzer::IncrementalSession::finish(void *, FrameSink) {
    return impl_ != nullptr && impl_->prepared && !impl_->failed;
}

void HarmonicContextAnalyzer::IncrementalSession::reset() noexcept {
    if (impl_) {
        impl_->prepared = false;
        impl_->failed = false;
        impl_->count = 0;
    }
}

std::optional<HarmonicContextTimeline>
HarmonicContextAnalyzer::analyze(const Config &config, std::span<const float> keys,
                                 std::span<const float> bass) {
    if (config.sampleRate != kRate || (!bass.empty() && bass.size() != keys.size()) ||
        !std::in_range<std::int64_t>(keys.size()) ||
        (config.scale != Scale::Unknown && config.scale != Scale::Major &&
         config.scale != Scale::Minor) ||
        (config.scale != Scale::Unknown && (config.keyRoot < 0 || config.keyRoot > 11))) {
        return std::nullopt;
    }
    const HarmonicContextTimeline::Config timelineConfig{
        config.sourceStart, static_cast<std::int64_t>(keys.size()), config.revision,
        config.storageBudgetBytes};
    const auto count = HarmonicContextTimeline::frameCountFor(timelineConfig);
    if (!count) {
        return std::nullopt;
    }
    if (*count == 0) {
        return HarmonicContextTimeline::create(timelineConfig, {});
    }
    std::vector<HarmonicContextFrame> frames(*count);
    auto analyzer = std::make_unique<KeysAnalysis>();
    std::optional<BassAnalysis> bassAnalyzer;
    if (!bass.empty()) {
        bassAnalyzer.emplace();
        HarmonicContextFrame unused{};
        for (int i = 0; i < kWindow - kHop; i += kHop) {
            bassAnalyzer->process(bass.subspan(i, kHop), unused);
        }
    }
    for (std::size_t i = 0; i < *count; ++i) {
        auto &frame = frames[i];
        const auto offset = i * kHop;
        const auto endOffset = offset + kWindow;
        frame.revision = config.revision;
        frame.frameIndex = config.sourceStart + static_cast<std::int64_t>(endOffset);
        const auto end =
            config.sourceStart + static_cast<std::int64_t>(std::min(keys.size(), endOffset + kHop));
        analyzer->process(keys.subspan(offset, kWindow), frame, end);
        if (bassAnalyzer) {
            bassAnalyzer->process(bass.subspan(endOffset - kHop, kHop), frame);
        }
        if (config.scale != Scale::Unknown) {
            frame.keyRoot = static_cast<std::uint8_t>(config.keyRoot);
            frame.scale = config.scale;
            frame.validFlags |= HarmonicContextFrame::ValidKey;
        }
    }
    return HarmonicContextTimeline::create(timelineConfig, std::move(frames));
}

} // namespace dsp::m5
