// Standalone evidence harness; does not register or replace repository tests.
// Usage: storage_witness <seconds> <fresh-output-dir> <keys-wav> [test-quota-bytes]
#include "dsp/PitchTracker.h"
#include "dsp/m5/HarmonicContextAnalyzer.h"
#include "dsp/m5/HarmonicContextTimeline.h"
#include "dsp/m5/KeysTailRenderer.h"
#include "dsp/m5/M5CacheStore.h"
#include "dsp/m5/M5FeatureExtractor.h"
#include "dsp/m5/M5Prefetch.h"
#include "dsp/m5/M5ResidentReader.h"
#include "dsp/m5/M5TimelineBuilder.h"
#include "dsp/m5/VoiceMasterMicroTuner.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <vector>

using namespace dsp::m5;
namespace {
constexpr std::int64_t kRate = 48000;
constexpr std::size_t kPage = 4096;
constexpr std::size_t kPcmSlots = 64; // 5.46 seconds, including active/pending room.
constexpr std::uint64_t kProductionQuota = 1ull << 30;
constexpr std::uint64_t kDefaultWitnessQuota = 16ull << 30;
constexpr std::uint32_t kStreams = M5PcmStream | M5ModulationStream | M5HarmonicStream;
using Clock = std::chrono::steady_clock;
struct FileCloser {
    void operator()(std::FILE *value) const noexcept {
        if (value != nullptr)
            std::fclose(value);
    }
};

using File = std::unique_ptr<std::FILE, FileCloser>;

void require(bool ok, const std::string &message) {
    if (!ok)
        throw std::runtime_error(message);
}
File file(const std::filesystem::path &path, const char *mode) {
    File result(std::fopen(path.c_str(), mode));
    require(result != nullptr, "open: " + path.string());
    return result;
}
long rss() {
    rusage value{};
    require(getrusage(RUSAGE_SELF, &value) == 0, "getrusage");
    return value.ru_maxrss;
}
double elapsed(Clock::time_point begin) {
    return std::chrono::duration<double>(Clock::now() - begin).count();
}
std::uint32_t u32(const unsigned char *p) {
    return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
           (std::uint32_t(p[3]) << 24);
}

// Repeats recorded audio; no synthetic fallback. RIFF chunk parsing avoids
// assuming a 44-byte header (ffmpeg WAVs also carry LIST metadata).
struct Wav {
    File input;
    std::int64_t data = 0;
    std::int64_t frames = 0;
    std::array<std::int16_t, 2 * kPage> scratch{};
    explicit Wav(const std::filesystem::path &path) : input(file(path, "rb")) {
        std::array<unsigned char, 12> header{};
        require(std::fread(header.data(), 1, header.size(), input.get()) == header.size() &&
                    std::memcmp(header.data(), "RIFF", 4) == 0 &&
                    std::memcmp(header.data() + 8, "WAVE", 4) == 0,
                "RIFF/WAVE header");
        bool format = false;
        std::array<unsigned char, 8> chunk{};
        while (std::fread(chunk.data(), 1, chunk.size(), input.get()) == chunk.size()) {
            const auto bytes = u32(chunk.data() + 4);
            const auto start = std::ftell(input.get());
            if (std::memcmp(chunk.data(), "fmt ", 4) == 0) {
                std::array<unsigned char, 16> fmt{};
                require(bytes >= fmt.size() &&
                            std::fread(fmt.data(), 1, fmt.size(), input.get()) == fmt.size(),
                        "WAV fmt");
                format = fmt[0] == 1 && fmt[1] == 0 && fmt[2] == 2 && fmt[3] == 0 &&
                         u32(fmt.data() + 4) == kRate && fmt[14] == 16 && fmt[15] == 0;
            } else if (std::memcmp(chunk.data(), "data", 4) == 0) {
                require(format && bytes >= 4 && bytes % 4 == 0, "stereo s16 48k WAV required");
                data = start;
                frames = bytes / 4;
                return;
            }
            require(std::fseek(input.get(), start + bytes + (bytes & 1u), SEEK_SET) == 0,
                    "WAV chunk seek");
        }
        throw std::runtime_error("WAV data missing");
    }
    void read(std::int64_t start, std::span<float> out) {
        std::size_t done = 0;
        while (done < out.size() / 2) {
            const auto at = (start + static_cast<std::int64_t>(done)) % frames;
            const auto count = std::min<std::size_t>(out.size() / 2 - done,
                                                     std::min<std::size_t>(kPage, frames - at));
            require(std::fseek(input.get(), data + at * 4, SEEK_SET) == 0 &&
                        std::fread(scratch.data(), 4, count, input.get()) == count,
                    "WAV PCM read");
            for (std::size_t i = 0; i < 2 * count; ++i)
                out[2 * done + i] = scratch[i] / 32768.0f;
            done += count;
        }
    }
};

M5RenderIdentity identity(std::int64_t frames) {
    M5RenderIdentity id{};
    id.project = 301;
    id.sourceRevision = id.sourcePcm = id.clipGeometry = id.roles = id.leadVocal = 1;
    id.settingsRevision = id.request = 1;
    id.modulation = 21;
    id.harmonic = 22;
    id.microTuner = id.reverb = id.tail = 1;
    id.endSample = frames;
    return id;
}
struct ModulationStoreSink {
    M5TimelineStore *store = nullptr;
    static bool put(void *context, const ModulationFrame &frame) noexcept {
        auto &self = *static_cast<ModulationStoreSink *>(context);
        return self.store != nullptr && self.store->append(frame);
    }
};

struct HarmonicStoreSink {
    M5TimelineStore *store = nullptr;
    std::string error;
    std::uint64_t bassFrames = 0;
    double bassEnergy = 0;
    static bool put(void *context, const HarmonicContextFrame &frame) noexcept {
        auto &self = *static_cast<HarmonicStoreSink *>(context);
        if ((frame.validFlags & HarmonicContextFrame::ValidBass) != 0) {
            ++self.bassFrames;
            self.bassEnergy += static_cast<double>(frame.bassMidiNote) * frame.bassMidiNote;
        }
        return self.store != nullptr && self.store->append(frame, &self.error);
    }
};

// All calls here are non-RT. The resident read itself receives only prepared
// immutable pages; backing-store work and reclamation surround the call.
struct PagedPcm {
    M5PcmStore &store;
    M5RenderIdentity id;
    M5PagePool pool{kPcmSlots, kPage * 2 * sizeof(float)};
    M5Prefetch prefetch{kPcmSlots};
    M5ResidentPcmReader reader;
    std::array<std::uint64_t, kPcmSlots> resident{};
    std::size_t residentCount = 0;
    std::array<float, 2 * kPage> scratch{};
    explicit PagedPcm(M5PcmStore &s)
        : store(s), id(s.config().identity),
          reader(&pool, id, 2, kPage, id.startSample, id.endSample, 101) {}
    void clear() {
        for (std::size_t i = 0; i < residentCount; ++i)
            require(pool.retirePublishedPage(resident[i], 101), "PCM retire");
        residentCount = 0;
    }
    bool read(std::int64_t start, std::span<float> out) {
        const auto first = static_cast<std::uint64_t>(start) / kPage;
        const auto last = (static_cast<std::uint64_t>(start) + out.size() / 2 - 1) / kPage;
        if (residentCount + last - first + 1 > kPcmSlots)
            clear();
        for (auto page = first; page <= last; ++page) {
            if (pool.isPublishedPage(page, 101))
                continue;
            const auto sample = static_cast<std::int64_t>(page * kPage);
            const auto count =
                static_cast<std::uint32_t>(std::min<std::int64_t>(kPage, id.endSample - sample));
            if (!prefetch.requestPage(page, sample, count) ||
                prefetch.service(store, pool, id, 101) != M5PrefetchStatus::Ready)
                return false;
            resident[residentCount++] = page;
        }
        return reader.read(start, out, id) == M5CacheStatus::Ready;
    }
    static bool planar(void *context, std::int64_t start, std::span<float> left,
                       std::span<float> right) {
        auto &self = *static_cast<PagedPcm *>(context);
        auto out = std::span(self.scratch).first(2 * left.size());
        if (!self.read(start, out))
            return false;
        for (std::size_t i = 0; i < left.size(); ++i) {
            left[i] = out[2 * i];
            right[i] = out[2 * i + 1];
        }
        return true;
    }
};
struct DrySink {
    M5PcmStore &store;
    std::array<float, 2 * kPage> block{};
    std::int64_t next = 0;
    static bool write(void *context, std::int64_t start, std::span<const float> left,
                      std::span<const float> right) {
        auto &self = *static_cast<DrySink *>(context);
        if (start != self.next)
            return false;
        for (std::size_t i = 0; i < left.size(); ++i) {
            self.block[2 * i] = left[i];
            self.block[2 * i + 1] = right[i];
        }
        self.next += static_cast<std::int64_t>(left.size());
        return self.store.append(std::span(self.block).first(2 * left.size()));
    }
};
struct WetStore {
    PagedPcm &source;
    File output;
    std::array<float, 2 * kPage> scratch{};
    static bool read(void *context, std::int64_t sample, std::span<float> out) {
        return static_cast<WetStore *>(context)->source.read(sample, out);
    }
    static bool add(void *context, std::int64_t sample, std::span<const float> in) {
        auto &self = *static_cast<WetStore *>(context);
        auto out = std::span(self.scratch).first(in.size());
        if (std::fseek(self.output.get(), sample * 8, SEEK_SET) != 0)
            return false;
        const auto got = std::fread(out.data(), sizeof(float), out.size(), self.output.get());
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(got), out.end(), 0.0f);
        for (std::size_t i = 0; i < in.size(); ++i) {
            out[i] += in[i];
            if (!std::isfinite(out[i]))
                return false;
        }
        return std::fseek(self.output.get(), sample * 8, SEEK_SET) == 0 &&
               std::fwrite(out.data(), sizeof(float), out.size(), self.output.get()) == out.size();
    }
};

double wetEnergy(File &output) {
    std::array<float, 2 * kPage> block{};
    require(std::fflush(output.get()) == 0, "wet flush for energy");
    require(std::fseek(output.get(), 0, SEEK_SET) == 0, "wet rewind for energy");
    double energy = 0;
    while (true) {
        const auto count = std::fread(block.data(), sizeof(float), block.size(), output.get());
        for (std::size_t i = 0; i < count; ++i) {
            require(std::isfinite(block[i]), "finite wet PCM");
            energy += static_cast<double>(block[i]) * block[i];
        }
        if (count != block.size()) {
            require(std::feof(output.get()) != 0, "wet energy read");
            break;
        }
    }
    return energy;
}

struct RenderObserver {
    std::size_t generationsCreated = 0;
    std::size_t generationsRetired = 0;
    std::size_t retirementCompleted = 0;
    std::size_t generationsExcited = 0;
    double excitationEnergy = 0;
    static void created(void *context, const KeysWetRouting::Generation &) noexcept {
        ++static_cast<RenderObserver *>(context)->generationsCreated;
    }
    static void retired(void *context, const KeysWetRouting::Generation &generation) noexcept {
        auto &self = *static_cast<RenderObserver *>(context);
        ++self.generationsRetired;
        (void)generation;
    }
    static void completed(void *context, const KeysWetRouting::Generation &) noexcept {
        ++static_cast<RenderObserver *>(context)->retirementCompleted;
    }
    static void excited(void *context, const KeysWetRouting::Generation &, double energy) noexcept {
        auto &self = *static_cast<RenderObserver *>(context);
        ++self.generationsExcited;
        self.excitationEnergy += energy;
    }
};

struct BassDiagnostic {
    std::vector<float> pcm;
    std::vector<dsp::PitchTracker::Result> results;
};

BassDiagnostic diagnoseBass(Wav &wav) {
    BassDiagnostic diagnostic;
    diagnostic.pcm.resize(static_cast<std::size_t>(wav.frames));
    std::array<float, 2 * kPage> block{};
    for (std::int64_t start = 0; start < wav.frames; start += kPage) {
        const auto count = std::min<std::int64_t>(kPage, wav.frames - start);
        auto out = std::span(block).first(2 * static_cast<std::size_t>(count));
        wav.read(start, out);
        for (std::size_t i = 0; i < static_cast<std::size_t>(count); ++i)
            diagnostic.pcm[static_cast<std::size_t>(start) + i] =
                0.5f * (out[2 * i] + out[2 * i + 1]);
    }
    dsp::PitchTracker tracker({dsp::PitchTracker::Algorithm::MPM, static_cast<std::int32_t>(kRate),
                               8192, 512, 55.0f, 120.0f, .8f, 1e-3f, false});
    diagnostic.results = tracker.processOffline(diagnostic.pcm.data(),
                                                static_cast<std::int64_t>(diagnostic.pcm.size()));
    return diagnostic;
}

void printBassDiagnostic(const BassDiagnostic &diagnostic) {
    std::int64_t invalidStart = -1;
    int lastNote = -1;
    for (const auto &result : diagnostic.results) {
        if (!result.voiced) {
            if (invalidStart < 0)
                invalidStart = result.frameIndex;
            continue;
        }
        if (invalidStart >= 0) {
            std::printf("bass_invalid_interval start=%lld end=%lld duration=%lld\n",
                        static_cast<long long>(invalidStart),
                        static_cast<long long>(result.frameIndex),
                        static_cast<long long>(result.frameIndex - invalidStart));
            invalidStart = -1;
        }
        if (lastNote != result.midiNote) {
            std::printf("bass_detected sample=%lld note=%d confidence=%.6f\n",
                        static_cast<long long>(result.frameIndex), result.midiNote,
                        result.confidence);
            lastNote = result.midiNote;
        }
    }
    if (invalidStart >= 0) {
        const auto end = diagnostic.pcm.size();
        std::printf("bass_invalid_interval start=%lld end=%zu duration=%lld\n",
                    static_cast<long long>(invalidStart), end,
                    static_cast<long long>(end) - invalidStart);
    }
}

void verifyPcm(M5PcmStore &store) {
    PagedPcm resident(store);
    std::array<float, 2 * kPage> a{}, b{};
    std::uint64_t floats = 0;
    double energy = 0;
    for (std::int64_t start = 0; start < store.config().endSample; start += kPage) {
        const auto count = std::min<std::int64_t>(kPage, store.config().endSample - start);
        auto got = std::span(a).first(2 * count);
        auto expected = std::span(b).first(2 * count);
        require(resident.read(start, got), "resident full PCM scan");
        require(store.read(start, expected, store.config().identity) == M5CacheStatus::Ready,
                "backing PCM oracle");
        require(std::memcmp(got.data(), expected.data(), got.size_bytes()) == 0, "PCM equality");
        for (float sample : got) {
            require(std::isfinite(sample), "finite PCM");
            energy += double(sample) * sample;
        }
        floats += got.size();
    }
    for (const auto start : {std::int64_t{4095}, store.config().endSample / 2 - 9,
                             store.config().endSample - 4097, std::int64_t{1}}) {
        auto got = std::span(a).first(1026);
        auto expected = std::span(b).first(1026);
        require(resident.read(start, got) && resident.read(start, got),
                "seek/repeated/cross-page read");
        require(store.read(start, expected, store.config().identity) == M5CacheStatus::Ready &&
                    std::memcmp(got.data(), expected.data(), got.size_bytes()) == 0,
                "seek equality");
    }
    resident.clear();
    require(energy > 0, "nonzero PCM");
    std::printf("PCM bitwise_equal_floats=%llu seek_cross_page_repeat=PASS energy=%.9g\n",
                static_cast<unsigned long long>(floats), energy);
}
template <typename Frame> void verifyTimeline(M5TimelineStore &store, bool isModulation) {
    M5PagePool pool(2, store.config().pageFrames * sizeof(Frame));
    M5Prefetch prefetch(2);
    M5ResidentTimelineReader reader(&pool, store.config(), store.frameCount(), isModulation, 202);
    for (std::uint64_t first = 0; first < store.frameCount(); first += store.config().pageFrames) {
        const auto count = static_cast<std::uint32_t>(
            std::min<std::uint64_t>(store.config().pageFrames, store.frameCount() - first));
        const auto page = first / store.config().pageFrames;
        require(prefetch.requestPage(page, first, count) &&
                    prefetch.service(store, pool, store.revision(), isModulation, 202) ==
                        M5PrefetchStatus::Ready,
                "timeline prefetch");
        for (std::uint64_t index = first; index < first + count; ++index) {
            Frame a{}, b{};
            require(reader.read(index, store.revision(), &a) == M5ReadStatus::Ready &&
                        reader.read(index, store.revision(), &a) == M5ReadStatus::Ready &&
                        store.read(index, store.revision(), &b) == M5ReadStatus::Ready,
                    "repeated resident timeline read");
            require(std::memcmp(&a, &b, sizeof(Frame)) == 0, "timeline byte equality");
        }
        require(pool.retirePublishedPage(page, 202), "timeline retirement");
    }
    Frame out{};
    require(reader.readAtSample(store.config().windowSize - 1, store.revision(), &out) ==
                M5ReadStatus::Neutral,
            "causal Neutral");
    std::printf("timeline kind=%s equal_frames=%llu repeat=PASS retirement=PASS\n",
                isModulation ? "modulation" : "harmonic",
                static_cast<unsigned long long>(store.frameCount()));
}

void revisions(M5PcmStore &store) {
    auto id = store.config().identity;
    auto next = id;
    ++next.request;
    M5PagePool pool(4, kPage * 2 * sizeof(float));
    M5Prefetch worker(4);
    require(worker.requestPage(0, 0, kPage) &&
                worker.service(store, pool, id, 301) == M5PrefetchStatus::Ready &&
                worker.requestPage(0, 0, kPage) &&
                worker.service(store, pool, id, 302) == M5PrefetchStatus::Ready,
            "active+pending pages");
    M5ResidentPcmReader active(&pool, id, 2, kPage, 0, id.endSample, 301);
    M5ResidentPcmReader pending(&pool, next, 2, kPage, 0, id.endSample, 302);
    std::array<float, 32> a{}, b{};
    require(active.read(0, a, id) == M5CacheStatus::Ready &&
                pending.read(0, b, next) == M5CacheStatus::Ready && a == b,
            "revision coexistence");
    require(active.read(0, a, next) == M5CacheStatus::Stale, "revision stale");
    require(pool.retirePublishedPage(0, 301), "active retirement");
    require(active.read(0, a, id) == M5CacheStatus::Missing &&
                pending.read(0, b, next) == M5CacheStatus::Ready,
            "old revision cannot see replacement");
    require(pool.retirePublishedPage(0, 302), "pending retirement");
    std::puts("active_pending_seek_retire=PASS (page protocol; not atomic bundle activation)");
}
} // namespace

template <class Inner> struct CountingHarmonicProvider final : HarmonicControlProvider {
    const Inner *inner = nullptr;
    mutable int lastBass = -1;
    mutable std::int64_t validBassNotes = 0;
    mutable std::vector<std::int64_t> validSamples;
    mutable std::vector<std::tuple<std::int64_t, int, int>> transitions;
    // Chronological traversal tracking. A lookup whose sample moves backwards
    // (or restarts a pass) cannot be a continuation of the previous pass, so
    // the running bass state is reset instead of synthesizing a transition.
    mutable std::int64_t lastSample = 0;
    mutable bool hasLastSample = false;
    mutable std::int64_t lastTransitionSample = -1;
    std::uint64_t identity() const noexcept override { return inner->identity(); }
    std::int64_t sourceRange() const noexcept override { return inner->sourceRange(); }
    std::int32_t sampleRate() const noexcept override { return inner->sampleRate(); }
    std::int32_t windowSize() const noexcept override { return inner->windowSize(); }
    std::int32_t hopSize() const noexcept override { return inner->hopSize(); }
    std::uint64_t frameCount() const noexcept override { return inner->frameCount(); }
    M5ControlStatus lookupAtSample(std::int64_t sample,
                                   HarmonicContextFrame &out) const noexcept override {
        // Detect a new chronological pass / backward seek / restart. Repeated
        // lookups at the same sample are treated as the same position.
        if (hasLastSample && sample < lastSample) {
            lastBass = -1;
            lastTransitionSample = -1;
        }
        hasLastSample = true;
        lastSample = sample;
        auto status = inner->lookupAtSample(sample, out);
        if (status == M5ControlStatus::Valid && out.bassMidiNote >= 0) {
            if (std::find(validSamples.begin(), validSamples.end(), sample) == validSamples.end()) {
                validSamples.push_back(sample);
                ++validBassNotes;
            }
            // Only a strictly forward move to a new sample can be a transition.
            // Repeated lookups at the same sample never create a transition.
            if (lastBass >= 0 && out.bassMidiNote != lastBass && sample != lastTransitionSample) {
                const bool seen =
                    std::any_of(transitions.begin(), transitions.end(),
                                [sample](const auto &t) { return std::get<0>(t) == sample; });
                if (!seen)
                    transitions.emplace_back(sample, lastBass, out.bassMidiNote);
                lastTransitionSample = sample;
            }
            lastBass = out.bassMidiNote;
        }
        return status;
    }
    M5ControlStatus readFrameByIndex(std::uint64_t index,
                                     HarmonicContextFrame &out) const noexcept override {
        return inner->readFrameByIndex(index, out);
    }
};

void transitionAccountingTests() {
    using Cfg = HarmonicContextTimeline::Config;
    auto makeTimeline = [&](std::int64_t frames, auto bassAt, auto validAt) {
        Cfg cfg{.sourceLength = frames, .revision = 9};
        auto count = *HarmonicContextTimeline::frameCountFor(cfg);
        std::vector<HarmonicContextFrame> harmonic(count);
        for (std::size_t i = 0; i < count; ++i) {
            harmonic[i].revision = 9;
            harmonic[i].frameIndex = HarmonicContextTimeline::kWindow +
                                     static_cast<std::int64_t>(i) * HarmonicContextTimeline::kHop;
            harmonic[i].validFlags = validAt(i, count) ? HarmonicContextFrame::ValidBass : 0;
            harmonic[i].bassMidiNote = bassAt(i, count);
        }
        auto tl = HarmonicContextTimeline::create(cfg, std::move(harmonic));
        require(tl.has_value(), "transition accounting timeline");
        return *tl;
    };

    // Chronological A -> B -> A
    {
        constexpr std::int64_t frames = 8192 + 3 * HarmonicContextTimeline::kHop + 10;
        auto tl = makeTimeline(
            frames,
            [](std::size_t i, std::size_t n) {
                if (i < n / 3)
                    return 40;
                if (i < 2 * n / 3)
                    return 45;
                return 40;
            },
            [](std::size_t, std::size_t) { return true; });
        InMemoryHarmonicProvider inner(&tl);
        CountingHarmonicProvider<InMemoryHarmonicProvider> w;
        w.inner = &inner;
        auto count = tl.frameCount();
        for (std::uint64_t i = 0; i < count; ++i) {
            HarmonicContextFrame f{};
            const std::int64_t sample =
                HarmonicContextTimeline::kWindow +
                static_cast<std::int64_t>(i) * HarmonicContextTimeline::kHop;
            w.lookupAtSample(sample, f);
        }
        require(w.transitions.size() == 2, "chronological aba transitions");
    }

    // Legitimate transition near the beginning
    {
        constexpr std::int64_t frames = 8192 + 4 * HarmonicContextTimeline::kHop + 10;
        auto tl = makeTimeline(
            frames, [](std::size_t i, std::size_t) { return i == 0 ? 40 : 45; },
            [](std::size_t, std::size_t) { return true; });
        InMemoryHarmonicProvider inner(&tl);
        CountingHarmonicProvider<InMemoryHarmonicProvider> w;
        w.inner = &inner;
        auto count = tl.frameCount();
        for (std::uint64_t i = 0; i < std::min<std::uint64_t>(count, 2); ++i) {
            HarmonicContextFrame f{};
            const std::int64_t sample =
                HarmonicContextTimeline::kWindow +
                static_cast<std::int64_t>(i) * HarmonicContextTimeline::kHop;
            w.lookupAtSample(sample, f);
        }
        require(w.transitions.size() == 1, "legitimate transition near beginning");
    }

    // Repeated lookup at the same sample
    {
        constexpr std::int64_t frames = 8192 + 4 * HarmonicContextTimeline::kHop + 10;
        auto tl = makeTimeline(
            frames, [](std::size_t i, std::size_t) { return i == 0 ? 40 : 45; },
            [](std::size_t, std::size_t) { return true; });
        InMemoryHarmonicProvider inner(&tl);
        CountingHarmonicProvider<InMemoryHarmonicProvider> w;
        w.inner = &inner;
        const std::int64_t sample = HarmonicContextTimeline::kWindow;
        HarmonicContextFrame f{};
        w.lookupAtSample(sample, f);
        const std::int64_t sample2 =
            HarmonicContextTimeline::kWindow + HarmonicContextTimeline::kHop;
        w.lookupAtSample(sample2, f);
        const std::size_t before = w.transitions.size();
        // repeated lookups at already visited samples
        w.lookupAtSample(sample, f);
        w.lookupAtSample(sample2, f);
        require(w.transitions.size() == before, "repeated lookup does not add transition");
    }

    // Backward lookup after reaching the end
    {
        constexpr std::int64_t frames = 8192 + 3 * HarmonicContextTimeline::kHop + 10;
        auto tl = makeTimeline(
            frames,
            [](std::size_t i, std::size_t n) {
                if (i < n / 3)
                    return 40;
                if (i < 2 * n / 3)
                    return 45;
                return 40;
            },
            [](std::size_t, std::size_t) { return true; });
        InMemoryHarmonicProvider inner(&tl);
        CountingHarmonicProvider<InMemoryHarmonicProvider> w;
        w.inner = &inner;
        auto count = tl.frameCount();
        for (std::uint64_t i = 0; i < count; ++i) {
            HarmonicContextFrame f{};
            const std::int64_t sample =
                HarmonicContextTimeline::kWindow +
                static_cast<std::int64_t>(i) * HarmonicContextTimeline::kHop;
            w.lookupAtSample(sample, f);
        }
        const std::size_t before = w.transitions.size();
        // backward to first frame
        HarmonicContextFrame f{};
        w.lookupAtSample(HarmonicContextTimeline::kWindow, f);
        require(w.transitions.size() == before, "backward lookup no false transition");
    }

    // Multiple traversal passes
    {
        constexpr std::int64_t frames = 8192 + 3 * HarmonicContextTimeline::kHop + 10;
        auto tl = makeTimeline(
            frames,
            [](std::size_t i, std::size_t n) {
                if (i < n / 3)
                    return 40;
                if (i < 2 * n / 3)
                    return 45;
                return 40;
            },
            [](std::size_t, std::size_t) { return true; });
        InMemoryHarmonicProvider inner(&tl);
        CountingHarmonicProvider<InMemoryHarmonicProvider> w;
        w.inner = &inner;
        auto count = tl.frameCount();
        for (int pass = 0; pass < 3; ++pass) {
            for (std::uint64_t i = 0; i < count; ++i) {
                HarmonicContextFrame f{};
                const std::int64_t sample =
                    HarmonicContextTimeline::kWindow +
                    static_cast<std::int64_t>(i) * HarmonicContextTimeline::kHop;
                w.lookupAtSample(sample, f);
            }
        }
        require(w.transitions.size() == 2, "multiple passes no duplicate transitions");
    }

    // Invalid bass intervals
    {
        constexpr std::int64_t frames = 8192 + 3 * HarmonicContextTimeline::kHop + 10;
        auto tl = makeTimeline(
            frames,
            [](std::size_t i, std::size_t n) {
                if (i >= n / 3 && i < 2 * n / 3)
                    return -1;
                return 40;
            },
            [](std::size_t i, std::size_t n) { return !(i >= n / 3 && i < 2 * n / 3); });
        InMemoryHarmonicProvider inner(&tl);
        CountingHarmonicProvider<InMemoryHarmonicProvider> w;
        w.inner = &inner;
        auto count = tl.frameCount();
        for (std::uint64_t i = 0; i < count; ++i) {
            HarmonicContextFrame f{};
            const std::int64_t sample =
                HarmonicContextTimeline::kWindow +
                static_cast<std::int64_t>(i) * HarmonicContextTimeline::kHop;
            w.lookupAtSample(sample, f);
        }
        require(w.transitions.size() == 0, "invalid bass intervals transitions");
    }

    std::printf("transition_accounting_tests=PASS\n");
}

void negativeControls() {
    constexpr std::int64_t frames = 16000;
    KeysWetConfig config;
    config.reverb.masterReverb.enabled = true;
    config.tailEnabled = true;
    auto runCase = [&](const char *name, auto bassAt, auto validAt) {
        HarmonicContextTimeline::Config cfg{.sourceLength = frames, .revision = 9};
        auto count = *HarmonicContextTimeline::frameCountFor(cfg);
        std::vector<HarmonicContextFrame> harmonic(count);
        for (std::size_t i = 0; i < count; ++i) {
            harmonic[i].revision = 9;
            harmonic[i].frameIndex = HarmonicContextTimeline::kWindow +
                                     static_cast<std::int64_t>(i) * HarmonicContextTimeline::kHop;
            harmonic[i].validFlags = validAt(i, count) ? HarmonicContextFrame::ValidBass : 0;
            harmonic[i].bassMidiNote = bassAt(i, count);
        }
        auto timeline = HarmonicContextTimeline::create(cfg, std::move(harmonic));
        require(timeline.has_value(), std::string(name) + ": timeline");
        InMemoryHarmonicProvider inner(&*timeline);
        CountingHarmonicProvider<InMemoryHarmonicProvider> wrapped;
        wrapped.inner = &inner;
        std::vector<float> input(2 * frames, 0.0f);
        KeysWetRenderRequest r{
            {.keysRevision = 1, .settingsRevision = 2, .endSample = frames, .sampleRate = kRate},
            std::span<const float>(input),
            {},
            nullptr,
            nullptr,
            config,
            {}};
        r.identity.harmonicRevision = 9;
        r.harmonic = &*timeline;
        r.harmonicProvider = &wrapped;
        auto result = KeysTailRenderer::render(r);
        require(result.status == RenderedWetStatus::Ready, std::string(name) + ": render");
        for (const auto &transition : wrapped.transitions)
            std::printf("  nc_%s transition sample=%lld prev=%d new=%d\n", name,
                        static_cast<long long>(std::get<0>(transition)), std::get<1>(transition),
                        std::get<2>(transition));
        std::printf("negative_control_%s transitions=%zu valid_bass=%lld\n", name,
                    wrapped.transitions.size(), static_cast<long long>(wrapped.validBassNotes));
        return wrapped.transitions.size();
    };
    require(runCase(
                "constant", [](std::size_t, std::size_t) { return 48; },
                [](std::size_t, std::size_t) { return true; }) == 0,
            "constant bass transitions");
    require(runCase(
                "absent", [](std::size_t, std::size_t) { return -1; },
                [](std::size_t, std::size_t) { return false; }) == 0,
            "absent bass transitions");
    require(runCase(
                "aba",
                [](std::size_t i, std::size_t n) {
                    if (i < n / 3)
                        return 48;
                    if (i < 2 * n / 3)
                        return 55;
                    return 48;
                },
                [](std::size_t, std::size_t) { return true; }) == 2,
            "aba bass transitions");
    require(runCase(
                "repeated", [](std::size_t, std::size_t) { return 48; },
                [](std::size_t, std::size_t) { return true; }) == 0,
            "repeated bass transitions");
    require(runCase(
                "invalid_gap",
                [](std::size_t i, std::size_t n) {
                    if (i >= n / 3 && i < 2 * n / 3)
                        return -1;
                    return 48;
                },
                [](std::size_t i, std::size_t n) { return !(i >= n / 3 && i < 2 * n / 3); }) == 0,
            "invalid gap bass transitions");
    std::printf("negative_controls=PASS\n");
}

int main(int argc, char **argv) {
    try {
        transitionAccountingTests();
        negativeControls();
        require(argc == 4 || argc == 5 || argc == 6 || argc == 7,
                "storage_witness seconds fresh-dir wav [quota] or seconds fresh-dir keys vocal "
                "bass [quota]");
        const auto frames = std::stoll(argv[1]) * kRate;
        require(frames > 8192, "duration");
        std::printf("bass_expected_transition sample=%lld note=45->40\n",
                    static_cast<long long>(4 * kRate));
        std::printf("bass_expected_transition sample=%lld note=40->45\n",
                    static_cast<long long>(8 * kRate));
        const std::filesystem::path root = argv[2];
        require(std::filesystem::create_directory(root), "fresh witness directory required");
        std::setvbuf(stdout, nullptr, _IOLBF, 0);
        Wav keysWav(argv[3]);
        std::unique_ptr<Wav> vocalOwned;
        std::unique_ptr<Wav> bassOwned;
        Wav *vocalWav = &keysWav;
        Wav *bassWav = &keysWav;
        if (argc >= 6) {
            vocalOwned = std::make_unique<Wav>(argv[4]);
            bassOwned = std::make_unique<Wav>(argv[5]);
            require(keysWav.frames == vocalOwned->frames && keysWav.frames == bassOwned->frames,
                    "role WAV frame counts must match");
            vocalWav = vocalOwned.get();
            bassWav = bassOwned.get();
        }
        const auto bassDiagnostic = diagnoseBass(*bassWav);
        printBassDiagnostic(bassDiagnostic);
        Wav &wav = keysWav;
        const auto id = identity(frames);
        const auto modulationCount =
            frames >= 2048 ? static_cast<std::uint64_t>(1 + (frames - 2048) / 512) : 0;
        const auto harmonicCount =
            frames > 8192 ? static_cast<std::uint64_t>(1 + (frames - 8192 - 1) / 512) : 0;
        const auto witnessQuota =
            (argc == 5 || argc == 7) ? std::stoull(argv[argc - 1]) : kDefaultWitnessQuota;
        require(witnessQuota >= kProductionQuota, "test quota must include production quota");
        M5Quota quota(witnessQuota);
        const auto reserved = static_cast<std::uint64_t>(frames) * 8 +
                              modulationCount * sizeof(ModulationFrame) +
                              harmonicCount * sizeof(HarmonicContextFrame) + 4096;
        std::string error;
        M5Quota productionQuota(kProductionQuota);
        auto productionAdmission = M5CacheTransaction::begin(
            root, "production-quota-check", id, kStreams, productionQuota, reserved, &error);
        if (reserved > kProductionQuota)
            require(!productionAdmission.valid(), "production quota must reject oversized witness");
        else
            require(productionAdmission.valid(), "production quota admission");
        std::printf("production_quota_bytes=%llu requested_bytes=%llu admission=%d\n",
                    static_cast<unsigned long long>(kProductionQuota),
                    static_cast<unsigned long long>(reserved), productionAdmission.valid());
        auto tx =
            M5CacheTransaction::begin(root, "dry-ready", id, kStreams, quota, reserved, &error);
        require(tx.valid(), "transaction: " + error);
        auto source = M5PcmStore::create(root / "source.bin",
                                         M5PcmConfig{id, 1, 2, kPage, 0, frames}, &error);
        require(source.valid(), "source create: " + error);
        std::array<float, 2 * kPage> block{};
        auto begin = Clock::now();
        for (std::int64_t start = 0; start < frames; start += kPage) {
            const auto count = std::min<std::int64_t>(kPage, frames - start);
            auto out = std::span(block).first(2 * count);
            wav.read(start, out);
            require(source.append(out, &error), "source append: " + error);
        }
        require(source.finalize(&error), "source finalize: " + error);
        std::printf("recorded_wav_frames=%lld looped_source_frames=%lld setup_seconds=%.3f\n",
                    static_cast<long long>(wav.frames), static_cast<long long>(frames),
                    elapsed(begin));
        auto modulationStore = M5TimelineStore::create(
            tx.modulationPath(), {21, kRate, 2048, 512, frames, 1, 256}, &error);
        auto harmonicStore = M5TimelineStore::create(
            tx.harmonicPath(), {22, kRate, 8192, 512, frames, 1, 256}, &error);
        require(modulationStore.valid() && harmonicStore.valid(), "timeline create: " + error);
        M5FeatureExtractor extractor;
        M5FeatureExtractor::IncrementalSession modulationSession(extractor);
        require(modulationSession.prepare(21, 0, frames), "modulation session prepare");
        ModulationStoreSink modulationSink{&modulationStore};
        HarmonicContextAnalyzer::Config harmonicConfig{.sourceStart = 0, .revision = 22};
        HarmonicContextAnalyzer::IncrementalSession harmonicSession(harmonicConfig);
        require(harmonicSession.prepare(frames), "harmonic session prepare");
        HarmonicStoreSink harmonicSink{&harmonicStore, {}};
        std::array<float, 2 * kPage> analysisBlock{};
        std::array<float, 2 * kPage> vocalBlock{};
        std::array<float, 2 * kPage> bassBlock{};
        for (std::int64_t start = 0; start < frames; start += kPage) {
            const auto count = std::min<std::int64_t>(kPage, frames - start);
            const auto block = std::span(analysisBlock).first(2 * static_cast<std::size_t>(count));
            require(source.read(start, block, id) == M5CacheStatus::Ready, "analysis source read");
            auto vocal = std::span(vocalBlock).first(2 * static_cast<std::size_t>(count));
            auto bassInput = std::span(bassBlock).first(2 * static_cast<std::size_t>(count));
            vocalWav->read(start, vocal);
            bassWav->read(start, bassInput);
            std::array<float, kPage> mono{};
            for (std::size_t i = 0; i < static_cast<std::size_t>(count); ++i) {
                mono[i] = 0.5f * (block[2 * i] + block[2 * i + 1]);
            }
            const auto samples =
                std::span<const float>(mono).first(static_cast<std::size_t>(count));
            std::array<float, kPage> vocalMono{};
            std::array<float, kPage> bassMono{};
            for (std::size_t i = 0; i < static_cast<std::size_t>(count); ++i) {
                vocalMono[i] = 0.5f * (vocal[2 * i] + vocal[2 * i + 1]);
                bassMono[i] = 0.5f * (bassInput[2 * i] + bassInput[2 * i + 1]);
            }
            const auto vocalSamples =
                std::span<const float>(vocalMono).first(static_cast<std::size_t>(count));
            const auto bassSamples =
                std::span<const float>(bassMono).first(static_cast<std::size_t>(count));
            require(modulationSession.consume(start, vocalSamples, samples, &modulationSink,
                                              ModulationStoreSink::put),
                    "incremental modulation");
            require(harmonicSession.consume(start, samples, bassSamples, &harmonicSink,
                                            HarmonicStoreSink::put),
                    "incremental harmonic: " + harmonicSink.error);
        }
        require(modulationSession.finish(&modulationSink, ModulationStoreSink::put) &&
                    modulationStore.finalize(&error),
                "modulation finalize: " + error);
        require(harmonicSession.finish(&harmonicSink, HarmonicStoreSink::put) &&
                    harmonicStore.finalize(&error),
                "harmonic finalize: " + error);
        std::printf("incremental_bass_frames=%llu bass_note_energy=%.9g\n",
                    static_cast<unsigned long long>(harmonicSink.bassFrames),
                    harmonicSink.bassEnergy);
        std::printf("incremental_build_frames=%llu/%llu builder_scratch_bytes=%zu maxRSS_KiB=%ld\n",
                    static_cast<unsigned long long>(modulationCount),
                    static_cast<unsigned long long>(harmonicCount),
                    256 * std::max(sizeof(ModulationFrame), sizeof(HarmonicContextFrame)), rss());
        auto reopenedModulation = M5TimelineStore::open(tx.modulationPath(), &error);
        auto reopenedHarmonic = M5TimelineStore::open(tx.harmonicPath(), &error);
        require(reopenedModulation.valid() && reopenedHarmonic.valid(), "open analysis stores");
        PagedModulationProvider modulationProvider(reopenedModulation);
        PagedHarmonicProvider harmonicProvider(reopenedHarmonic);
        require(modulationProvider.frameCount() == modulationCount &&
                    harmonicProvider.frameCount() == harmonicCount,
                "incremental exact counts");
        CountingHarmonicProvider<PagedHarmonicProvider> countingHarmonic;
        countingHarmonic.inner = &harmonicProvider;
        const auto controlBytes = 2 * PagedModulationProvider::kCachePages *
                                      M5TimelineStore::kPageFrames * sizeof(ModulationFrame) +
                                  2 * PagedHarmonicProvider::kCachePages *
                                      M5TimelineStore::kPageFrames * sizeof(HarmonicContextFrame);
        std::printf(
            "paged_control_cache_capacity_bytes=%zu timeline_budget_bytes=%u budget_pass=%d\n",
            controlBytes, 32u * 1024u * 1024u, controlBytes <= 32u * 1024u * 1024u);
        PagedPcm paged(source);
        auto dry =
            M5PcmStore::create(tx.pcmPath(), M5PcmConfig{id, 7, 2, kPage, 0, frames}, &error);
        require(dry.valid(), "dry create");
        DrySink sink{dry};
        VoiceMasterMicroTuner tuner;
        begin = Clock::now();
        require(tuner.renderContinuous({&paged, PagedPcm::planar}, {&sink, DrySink::write}, frames,
                                       modulationProvider, 21) == PitchRenderStatus::Complete,
                "dry continuous render");
        require(sink.next == frames && dry.finalize(&error), "dry complete/finalize");
        ModulationFrame sampledControl{};
        std::uint64_t validPitchFrames = 0;
        for (std::uint64_t index = 0; index < modulationProvider.frameCount(); ++index) {
            if (modulationProvider.readFrameByIndex(index, sampledControl) ==
                    M5ControlStatus::Valid &&
                (sampledControl.validFlags & ModulationFrame::ValidPitch) != 0)
                ++validPitchFrames;
        }
        std::printf("valid_pitch_frames=%llu\n", static_cast<unsigned long long>(validPitchFrames));
        require(validPitchFrames != 0, "incremental provider has no valid pitch frames");
        require(validPitchFrames < modulationCount, "fixture lacks invalid/silence intervals");
        std::printf("dry_frames=%lld seconds=%.3f final_shift_cents=%.9g maxRSS_KiB=%ld\n",
                    static_cast<long long>(sink.next), elapsed(begin), tuner.currentShiftCents(),
                    rss());
        require(std::fabs(tuner.currentShiftCents()) > 0.0, "nonzero pitch shift required");
        require(tx.commitIfCurrent(id, &error), "commit complete bundle: " + error);
        M5CacheManifest manifest{};
        require(M5CacheTransaction::readReady(tx.finalPath(), id, &manifest, &error),
                "manifest: " + error);
        require(manifest.completedStreams == kStreams &&
                    manifest.pcmFrames == static_cast<std::uint64_t>(frames) &&
                    manifest.modulationFrames == modulationCount &&
                    manifest.harmonicFrames == harmonicCount,
                "manifest exact counts");
        auto reopened = M5PcmStore::open(tx.finalPath() / "pcm.bin", &error);
        auto committedModulation = M5TimelineStore::open(tx.finalPath() / "modulation.bin", &error);
        auto committedHarmonic = M5TimelineStore::open(tx.finalPath() / "harmonic.bin", &error);
        require(reopened.valid() && reopenedModulation.valid() && reopenedHarmonic.valid(),
                "reopen stores");
        verifyPcm(reopened);
        verifyTimeline<ModulationFrame>(committedModulation, true);
        verifyTimeline<HarmonicContextFrame>(committedHarmonic, false);
        revisions(reopened);
        // The transaction publishes by renaming its temporary directory. Reopen
        // providers from the Ready bundle before measuring downstream behavior;
        // a provider bound to the build path would report Missing, not evidence.
        PagedModulationProvider committedModulationProvider(committedModulation);
        PagedHarmonicProvider committedHarmonicProvider(committedHarmonic);
        CountingHarmonicProvider<PagedHarmonicProvider> committedCountingHarmonic;
        committedCountingHarmonic.inner = &committedHarmonicProvider;
        std::int64_t bassFrames = 0;
        std::int64_t expectedTransitions = 0;
        int expectedLast = -1;
        for (std::uint64_t index = 0; index < committedHarmonicProvider.frameCount(); ++index) {
            HarmonicContextFrame frame{};
            if (committedHarmonicProvider.readFrameByIndex(index, frame) ==
                    M5ControlStatus::Valid &&
                frame.bassMidiNote >= 0) {
                ++bassFrames;
                if (expectedLast >= 0 && frame.bassMidiNote != expectedLast)
                    ++expectedTransitions;
                expectedLast = frame.bassMidiNote;
            }
        }
        WetStore wet{paged, file(root / "wet-reference.f32", "w+b")};
        RenderObserver observer;
        KeysWetConfig config;
        config.reverb.masterReverb.enabled = true;
        config.tailEnabled = true;
        KeysWetStreamRequest request{};
        request.identity = {.keysRevision = 1,
                            .modulationRevision = 21,
                            .harmonicRevision = 22,
                            .settingsRevision = 1,
                            .endSample = frames,
                            .sampleRate = kRate};
        request.initial = config;
        request.context = &wet;
        request.readSend = WetStore::read;
        request.accumulate = WetStore::add;
        request.modulationProvider = &committedModulationProvider;
        request.harmonicProvider = &committedCountingHarmonic;
        const KeysWetRenderObserver renderObserver{
            &observer, RenderObserver::created, RenderObserver::retired, RenderObserver::completed,
            RenderObserver::excited};
        request.observer = &renderObserver;
        begin = Clock::now();
        require(KeysTailRenderer::renderContinuous(request) == RenderedWetStatus::Ready,
                "wet continuous");
        const auto measuredWetEnergy = wetEnergy(wet.output);
        const auto wetBytes = std::filesystem::file_size(root / "wet-reference.f32");
        require(wetBytes == static_cast<std::uint64_t>(frames) * 8, "wet exact frame count");
        const auto bassChanges = committedCountingHarmonic.transitions.size();
        for (const auto &transition : committedCountingHarmonic.transitions) {
            std::printf("bass_transition sample=%lld prev=%d new=%d\n",
                        static_cast<long long>(std::get<0>(transition)), std::get<1>(transition),
                        std::get<2>(transition));
        }
        std::printf(
            "wet_frames=%lld seconds=%.3f measured_transitions=%zu expected_transitions=%lld "
            "harmonic_bass_frames=%lld valid_bass_notes=%lld wet_generations_created=%zu "
            "wet_generations_retired=%zu new_generation_excitation=%zu retirement_completion=%zu "
            "wet_energy=%.9g maxRSS_KiB=%ld\n",
            static_cast<long long>(frames), elapsed(begin), bassChanges,
            static_cast<long long>(expectedTransitions), static_cast<long long>(bassFrames),
            static_cast<long long>(committedCountingHarmonic.validBassNotes),
            observer.generationsCreated, observer.generationsRetired, observer.generationsExcited,
            observer.retirementCompleted, measuredWetEnergy, rss());
        require(bassChanges >= 2, "requires at least two measured bass transitions");
        require(observer.generationsCreated == bassChanges + 1,
                "renderer lifecycle creation count mismatch");
        require(observer.generationsRetired == bassChanges &&
                    observer.retirementCompleted == observer.generationsRetired,
                "renderer lifecycle retirement was not completed");
        require(observer.generationsExcited == observer.generationsCreated &&
                    observer.excitationEnergy > 0,
                "renderer lifecycle excitation was not measured");
        require(measuredWetEnergy > 0, "nonzero wet PCM energy required");
        // A second complete full-length stream must use the same aggregate quota.
        const auto dryReserved = quota.used();
        auto wetTx = M5CacheTransaction::begin(root, "wet-ready", id, M5PcmStream, quota,
                                               wetBytes + 192, &error);
        const bool wetFits = wetTx.valid();
        require(wetFits, "extended witness quota must admit the wet stream");
        std::printf("aggregate_quota_bytes=%llu dry_reserved_bytes=%llu wet_requested_bytes=%llu "
                    "wet_admitted=%d\n",
                    static_cast<unsigned long long>(witnessQuota),
                    static_cast<unsigned long long>(dryReserved),
                    static_cast<unsigned long long>(wetBytes + 192), wetFits);
        if (wetFits) {
            auto wetPcm = M5PcmStore::create(wetTx.pcmPath(),
                                             M5PcmConfig{id, 8, 2, kPage, 0, frames}, &error);
            require(wetPcm.valid(), "wet cache create");
            std::rewind(wet.output.get());
            for (std::int64_t start = 0; start < frames; start += kPage) {
                const auto count = std::min<std::int64_t>(kPage, frames - start);
                auto out = std::span(block).first(2 * count);
                require(std::fread(out.data(), sizeof(float), out.size(), wet.output.get()) ==
                                out.size() &&
                            wetPcm.append(out, &error),
                        "wet import");
            }
            require(wetPcm.finalize(&error) && wetTx.commitIfCurrent(id, &error),
                    "wet commit: " + error);
            auto readyWet = M5PcmStore::open(wetTx.finalPath() / "pcm.bin", &error);
            verifyPcm(readyWet);
        }
        const auto pcmCapacity = 2 * kPcmSlots * kPage * 2 * sizeof(float);
        const auto analysisPageCapacity =
            2 * 256 * (sizeof(ModulationFrame) + sizeof(HarmonicContextFrame));
        std::printf("measured_pcm_payload_capacity_bytes=%zu analysis_page_capacity_bytes=%zu "
                    "control_capacity_bytes=%zu peak_reserved_disk_bytes=%llu maxRSS_KiB=%ld\n",
                    pcmCapacity, analysisPageCapacity, controlBytes,
                    static_cast<unsigned long long>(quota.used()), rss());
        std::puts("STORAGE_WITNESS=PASS; BOUNDED_INCREMENTAL_ANALYSIS=PASS; "
                  "PAGED_PROVIDER_DRY_WET=PASS; GATE_VERDICT_SEPARATE");
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "STORAGE_WITNESS=FAIL %s\n", error.what());
        return 1;
    }
}
