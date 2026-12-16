#include "dsp/m5/M5TimelineStore.h"

#include <cstring>
#include <fstream>
#include <limits>

namespace dsp::m5 {
namespace {
constexpr char kMagic[] = "M5TLN01";
constexpr std::size_t kHeader = 64;
template <typename T> void put(std::ofstream &f, T v) {
    f.write(reinterpret_cast<const char *>(&v), sizeof(v));
}
template <typename T> bool get(std::ifstream &f, T &v) {
    return static_cast<bool>(f.read(reinterpret_cast<char *>(&v), sizeof(v)));
}
bool checkedAdd(std::uint64_t a, std::uint64_t b, std::uint64_t &out) {
    if (b > std::numeric_limits<std::uint64_t>::max() - a)
        return false;
    out = a + b;
    return true;
}
} // namespace

struct M5TimelineStore::Impl {
    std::filesystem::path path;
};

M5TimelineStore::M5TimelineStore(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
M5TimelineStore::~M5TimelineStore() = default;
M5TimelineStore::M5TimelineStore(M5TimelineStore &&) noexcept = default;
M5TimelineStore &M5TimelineStore::operator=(M5TimelineStore &&) noexcept = default;

M5TimelineStore M5TimelineStore::create(const std::filesystem::path &path,
                                        const M5TimelineStoreConfig &cfg, std::string *error) {
    M5TimelineStore result(std::make_unique<Impl>(Impl{path}));
    result.config_ = cfg;
    if (cfg.revision == 0 || cfg.sampleRate <= 0 || cfg.windowSize <= 0 || cfg.hopSize <= 0 ||
        cfg.sourceLength < 0 || cfg.pageFrames == 0) {
        if (error)
            *error = "invalid timeline config";
        return result;
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        if (error)
            *error = "cannot create timeline";
        return result;
    }
    file.write(kMagic, sizeof(kMagic) - 1);
    put(file, kFormatVersion);
    put(file, std::uint32_t{0});
    put(file, cfg.revision);
    put(file, cfg.sampleRate);
    put(file, cfg.windowSize);
    put(file, cfg.hopSize);
    put(file, cfg.sourceLength);
    put(file, cfg.algorithmVersion);
    put(file, cfg.pageFrames);
    put(file, std::uint64_t{0});
    const std::uint8_t padding[5]{};
    file.write(reinterpret_cast<const char *>(padding), sizeof(padding));
    if (!file) {
        if (error)
            *error = "cannot write timeline header";
        return result;
    }
    result.valid_ = true;
    return result;
}

M5TimelineStore M5TimelineStore::open(const std::filesystem::path &path, std::string *error) {
    M5TimelineStore result(std::make_unique<Impl>(Impl{path}));
    std::ifstream file(path, std::ios::binary);
    char magic[sizeof(kMagic) - 1]{};
    std::uint32_t version = 0, kind = 0, page = 0, algorithm = 0;
    std::uint64_t revision = 0, count = 0;
    std::int32_t rate = 0, window = 0, hop = 0;
    std::int64_t length = 0;
    if (!file.read(magic, sizeof(magic)) || std::memcmp(magic, kMagic, sizeof(magic)) != 0 ||
        !get(file, version) || !get(file, kind) || !get(file, revision) || !get(file, rate) ||
        !get(file, window) || !get(file, hop) || !get(file, length) || !get(file, algorithm) ||
        !get(file, page) || !get(file, count) || version != kFormatVersion || revision == 0 ||
        (kind != 1 && kind != 2) || page == 0 || length < 0) {
        if (error)
            *error = "malformed timeline header";
        return result;
    }
    result.config_ = {revision, rate, window, hop, length, algorithm, page};
    result.modulation_ = kind == 1;
    result.frameCount_ = count;
    std::uint64_t bytes = 0, payload = result.modulation_ ? sizeof(ModulationFrame)
                                                          : sizeof(HarmonicContextFrame);
    std::uint64_t payloadBytes = 0;
    if (payload != 0 && count > std::numeric_limits<std::uint64_t>::max() / payload)
        payloadBytes = std::numeric_limits<std::uint64_t>::max();
    else
        payloadBytes = count * payload;
    std::error_code fileError;
    if (!checkedAdd(kHeader, payloadBytes, bytes) ||
        std::filesystem::file_size(path, fileError) != bytes || fileError) {
        if (error)
            *error = "truncated timeline";
        return result;
    }
    result.valid_ = true;
    result.finalized_ = true;
    return result;
}

bool M5TimelineStore::backingFileMatches() const {
    if (!valid_ || !finalized_)
        return false;
    const auto stored = open(impl_->path);
    const auto &config = stored.config_;
    return stored.valid_ && stored.modulation_ == modulation_ &&
           stored.frameCount_ == frameCount_ && config.revision == config_.revision &&
           config.sampleRate == config_.sampleRate && config.windowSize == config_.windowSize &&
           config.hopSize == config_.hopSize && config.sourceLength == config_.sourceLength &&
           config.algorithmVersion == config_.algorithmVersion &&
           config.pageFrames == config_.pageFrames;
}

bool M5TimelineStore::append(const ModulationFrame &frame, std::string *error) {
    if (!valid_ || finalized_ || (!modulation_ && frameCount_ != 0)) {
        if (error)
            *error = "wrong timeline state";
        return false;
    }
    if (frame.revision != config_.revision) {
        if (error)
            *error = "stale frame";
        return false;
    }
    if (frameCount_ == 0)
        modulation_ = true;
    std::fstream file(impl_->path, std::ios::binary | std::ios::in | std::ios::out);
    file.seekp(0, std::ios::end);
    file.write(reinterpret_cast<const char *>(&frame), sizeof(frame));
    if (!file) {
        if (error)
            *error = "timeline write failed";
        return false;
    }
    ++frameCount_;
    return true;
}
bool M5TimelineStore::append(const HarmonicContextFrame &frame, std::string *error) {
    if (!valid_ || finalized_ || (modulation_ && frameCount_ != 0)) {
        if (error)
            *error = "wrong timeline state";
        return false;
    }
    if (frame.revision != config_.revision) {
        if (error)
            *error = "stale frame";
        return false;
    }
    if (frameCount_ == 0)
        modulation_ = false;
    std::fstream file(impl_->path, std::ios::binary | std::ios::in | std::ios::out);
    file.seekp(0, std::ios::end);
    file.write(reinterpret_cast<const char *>(&frame), sizeof(frame));
    if (!file) {
        if (error)
            *error = "timeline write failed";
        return false;
    }
    ++frameCount_;
    return true;
}
bool M5TimelineStore::append(std::span<const ModulationFrame> frames, std::string *error) {
    if (!valid_ || finalized_ || frames.empty() || (!modulation_ && frameCount_ != 0)) {
        if (error)
            *error = "wrong timeline state";
        return false;
    }
    for (const auto &frame : frames) {
        if (frame.revision != config_.revision) {
            if (error)
                *error = "stale frame";
            return false;
        }
    }
    std::fstream file(impl_->path, std::ios::binary | std::ios::in | std::ios::out);
    file.seekp(0, std::ios::end);
    file.write(reinterpret_cast<const char *>(frames.data()),
               static_cast<std::streamsize>(frames.size_bytes()));
    if (!file) {
        if (error)
            *error = "timeline write failed";
        return false;
    }
    modulation_ = true;
    frameCount_ += frames.size();
    return true;
}
bool M5TimelineStore::append(std::span<const HarmonicContextFrame> frames, std::string *error) {
    if (!valid_ || finalized_ || frames.empty() || (modulation_ && frameCount_ != 0)) {
        if (error)
            *error = "wrong timeline state";
        return false;
    }
    for (const auto &frame : frames) {
        if (frame.revision != config_.revision) {
            if (error)
                *error = "stale frame";
            return false;
        }
    }
    std::fstream file(impl_->path, std::ios::binary | std::ios::in | std::ios::out);
    file.seekp(0, std::ios::end);
    file.write(reinterpret_cast<const char *>(frames.data()),
               static_cast<std::streamsize>(frames.size_bytes()));
    if (!file) {
        if (error)
            *error = "timeline write failed";
        return false;
    }
    modulation_ = false;
    frameCount_ += frames.size();
    return true;
}
bool M5TimelineStore::finalize(std::string *error) {
    if (!valid_ || finalized_ || frameCount_ == 0) {
        if (error)
            *error = "cannot finalize timeline";
        return false;
    }
    std::fstream file(impl_->path, std::ios::binary | std::ios::in | std::ios::out);
    file.seekp(11); // magic (7) + version (4)
    const std::uint32_t kind = modulation_ ? 1u : 2u;
    file.write(reinterpret_cast<const char *>(&kind), sizeof(kind));
    file.seekp(51);
    file.write(reinterpret_cast<const char *>(&frameCount_), sizeof(frameCount_));
    if (!file) {
        if (error)
            *error = "timeline finalization failed";
        return false;
    }
    finalized_ = true;
    return true;
}
std::uint64_t M5TimelineStore::serializedBytes() const noexcept {
    const auto size = modulation_ ? sizeof(ModulationFrame) : sizeof(HarmonicContextFrame);
    if (frameCount_ > (std::numeric_limits<std::uint64_t>::max() - kHeader) / size)
        return std::numeric_limits<std::uint64_t>::max();
    return kHeader + frameCount_ * size;
}

template <typename Frame>
M5ReadStatus readFrame(const M5TimelineStore::Impl *impl, const M5TimelineStoreConfig &cfg,
                       std::uint64_t count, std::uint64_t index, std::uint64_t expected, Frame *out,
                       bool expectedKind) noexcept {
    if (impl == nullptr || out == nullptr || expected == 0 || expected != cfg.revision ||
        !expectedKind || index >= count)
        return expected != cfg.revision ? M5ReadStatus::Stale : M5ReadStatus::Missing;
    std::ifstream f(impl->path, std::ios::binary);
    if (!f)
        return M5ReadStatus::Missing;
    const std::uint64_t offset = kHeader + index * sizeof(Frame);
    if (offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max()))
        return M5ReadStatus::Invalid;
    f.seekg(static_cast<std::streamoff>(offset));
    if (!f.read(reinterpret_cast<char *>(out), sizeof(Frame)) || out->revision != expected)
        return M5ReadStatus::Invalid;
    return M5ReadStatus::Ready;
}
M5ReadStatus M5TimelineStore::read(std::uint64_t i, std::uint64_t rev,
                                   ModulationFrame *out) const noexcept {
    return readFrame(impl_.get(), config_, frameCount_, i, rev, out, modulation_);
}
M5ReadStatus M5TimelineStore::read(std::uint64_t i, std::uint64_t rev,
                                   HarmonicContextFrame *out) const noexcept {
    return readFrame(impl_.get(), config_, frameCount_, i, rev, out, !modulation_);
}
} // namespace dsp::m5
