#include "dsp/m5/M5CacheStore.h"
#include "M5PreparationMemoryScope.h"
#include "dsp/m5/M5TimelineStore.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <limits>
#include <string_view>
#include <sys/file.h>
#include <system_error>
#include <unistd.h>

namespace dsp::m5 {
namespace {
constexpr char kMagic[] = "M5PCM01";
// 7-byte magic + scalar metadata + 29 bytes of reserved padding.  Keep this
// explicit: the frame-count field is at byte 155 and the payload starts at 192.
constexpr std::uint64_t kHeader = 192;
template <typename T> void put(std::ofstream &f, T v) {
    f.write(reinterpret_cast<const char *>(&v), sizeof(v));
}
template <typename T> bool get(std::ifstream &f, T &v) {
    return static_cast<bool>(f.read(reinterpret_cast<char *>(&v), sizeof(v)));
}
bool add(std::uint64_t a, std::uint64_t b, std::uint64_t &out) {
    if (b > std::numeric_limits<std::uint64_t>::max() - a)
        return false;
    out = a + b;
    return true;
}
bool multiply(std::uint64_t a, std::uint64_t b, std::uint64_t &out) {
    if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a)
        return false;
    out = a * b;
    return true;
}
void writeIdentity(std::ofstream &f, const M5RenderIdentity &id) {
    put(f, id.project);
    put(f, id.sourceRevision);
    put(f, id.settingsRevision);
    put(f, id.request);
    put(f, id.sampleRate);
    put(f, id.startSample);
    put(f, id.endSample);
    put(f, id.sourcePcm);
    put(f, id.clipGeometry);
    put(f, id.roles);
    put(f, id.leadVocal);
    put(f, id.modulation);
    put(f, id.harmonic);
    put(f, id.microTuner);
    put(f, id.reverb);
    put(f, id.tail);
    put(f, id.algorithm);
    put(f, id.cacheFormat);
}
bool readIdentity(std::ifstream &f, M5RenderIdentity &id) {
    return get(f, id.project) && get(f, id.sourceRevision) && get(f, id.settingsRevision) &&
           get(f, id.request) && get(f, id.sampleRate) && get(f, id.startSample) &&
           get(f, id.endSample) && get(f, id.sourcePcm) && get(f, id.clipGeometry) &&
           get(f, id.roles) && get(f, id.leadVocal) && get(f, id.modulation) &&
           get(f, id.harmonic) && get(f, id.microTuner) && get(f, id.reverb) && get(f, id.tail) &&
           get(f, id.algorithm) && get(f, id.cacheFormat);
}
constexpr char kManifestMagic[] = "M5BNDL01";
constexpr std::uint32_t kManifestVersion = 1;
} // namespace
M5PcmStore::~M5PcmStore() = default;
M5PcmStore::M5PcmStore(M5PcmStore &&) noexcept = default;
M5PcmStore &M5PcmStore::operator=(M5PcmStore &&) noexcept = default;

M5PcmStore M5PcmStore::create(const std::filesystem::path &path, const M5PcmConfig &cfg,
                              std::string *error, M5MetadataAllocator<char> allocator) {
    M5PcmStore r(M5CachePath(path.c_str(), allocator));
    r.config_ = cfg;
    if (!cfg.identity.valid() || cfg.channels == 0 || cfg.pageFrames == 0 ||
        cfg.startSample != cfg.identity.startSample || cfg.endSample != cfg.identity.endSample ||
        cfg.identity.sampleRate <= 0 || cfg.endSample < cfg.startSample) {
        if (error)
            *error = "invalid PCM config";
        return r;
    }
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) {
        if (error)
            *error = "cannot create PCM";
        return r;
    }
    f.write(kMagic, sizeof(kMagic) - 1);
    put(f, kFormatVersion);
    put(f, cfg.channels);
    put(f, cfg.pageFrames);
    put(f, cfg.identity.project);
    put(f, cfg.identity.sourceRevision);
    put(f, cfg.identity.settingsRevision);
    put(f, cfg.identity.request);
    put(f, cfg.identity.sampleRate);
    put(f, cfg.identity.startSample);
    put(f, cfg.identity.endSample);
    put(f, cfg.identity.sourcePcm);
    put(f, cfg.identity.clipGeometry);
    put(f, cfg.identity.roles);
    put(f, cfg.identity.leadVocal);
    put(f, cfg.identity.modulation);
    put(f, cfg.identity.harmonic);
    put(f, cfg.identity.microTuner);
    put(f, cfg.identity.reverb);
    put(f, cfg.identity.tail);
    put(f, cfg.identity.algorithm);
    put(f, cfg.identity.cacheFormat);
    put(f, cfg.stream);
    put(f, std::uint64_t{0});
    const std::uint8_t pad[29]{};
    f.write(reinterpret_cast<const char *>(pad), sizeof(pad));
    if (!f) {
        if (error)
            *error = "cannot write PCM header";
        return r;
    }
    r.valid_ = true;
    return r;
}
M5PcmStore M5PcmStore::open(const std::filesystem::path &path, std::string *error) {
    M5PcmStore r(M5CachePath(path.c_str()));
    std::ifstream f(path, std::ios::binary);
    char magic[7]{};
    std::uint32_t version = 0, channels = 0, page = 0, stream = 0, algorithm = 0, cacheFormat = 0;
    std::uint64_t project = 0, source = 0, settings = 0, request = 0, sourcePcm = 0, geometry = 0,
                  roles = 0, lead = 0, modulation = 0, harmonic = 0, tuner = 0, reverb = 0,
                  tail = 0, count = 0;
    std::int32_t rate = 0;
    std::int64_t start = 0, end = 0;
    if (!f.read(magic, 7) || std::memcmp(magic, kMagic, 7) != 0 || !get(f, version) ||
        !get(f, channels) || !get(f, page) || !get(f, project) || !get(f, source) ||
        !get(f, settings) || !get(f, request) || !get(f, rate) || !get(f, start) || !get(f, end) ||
        !get(f, sourcePcm) || !get(f, geometry) || !get(f, roles) || !get(f, lead) ||
        !get(f, modulation) || !get(f, harmonic) || !get(f, tuner) || !get(f, reverb) ||
        !get(f, tail) || !get(f, algorithm) || !get(f, cacheFormat) || !get(f, stream) ||
        !get(f, count) || version != kFormatVersion || channels == 0 || page == 0 || end < start ||
        rate <= 0 || start < 0 || count > static_cast<std::uint64_t>(end - start)) {
        if (error)
            *error = "malformed PCM header";
        return r;
    }
    r.config_.identity = {project,  source,    settings, request, rate,      start,
                          end,      sourcePcm, geometry, roles,   lead,      modulation,
                          harmonic, tuner,     reverb,   tail,    algorithm, cacheFormat};
    r.config_.channels = channels;
    r.config_.pageFrames = page;
    r.config_.startSample = start;
    r.config_.endSample = end;
    r.config_.stream = stream;
    r.frameCount_ = count;
    std::uint64_t payload = 0, bytes = 0;
    std::uint64_t samples = 0, payloadBytes = 0;
    if (!multiply(count, channels, samples) || !multiply(samples, sizeof(float), payloadBytes) ||
        !add(kHeader, payloadBytes, bytes)) {
        if (error)
            *error = "PCM size overflow";
        return r;
    }
    payload = bytes;
    std::error_code fileError;
    if (std::filesystem::file_size(path, fileError) != payload || fileError) {
        if (error)
            *error = "truncated PCM";
        return r;
    }
    r.valid_ = true;
    r.finalized_ = true;
    return r;
}

bool M5PcmStore::backingFileMatches() const {
    if (!valid_ || !finalized_)
        return false;
    const auto stored = open(path_.c_str());
    return stored.valid_ && stored.config_.identity == config_.identity &&
           stored.config_.channels == config_.channels &&
           stored.config_.pageFrames == config_.pageFrames &&
           stored.config_.stream == config_.stream && stored.frameCount_ == frameCount_;
}
bool M5PcmStore::append(std::span<const float> data, std::string *error) {
    if (!valid_ || finalized_ || data.empty() || data.size() % config_.channels != 0) {
        if (error)
            *error = "invalid PCM append";
        return false;
    }
    const auto newFrames = data.size() / config_.channels;
    if (newFrames >
        static_cast<std::uint64_t>(config_.endSample - config_.startSample) - frameCount_) {
        if (error)
            *error = "PCM range exceeded";
        return false;
    }
    std::fstream f(path_.c_str(), std::ios::binary | std::ios::in | std::ios::out);
    f.seekp(0, std::ios::end);
    f.write(reinterpret_cast<const char *>(data.data()),
            static_cast<std::streamsize>(data.size_bytes()));
    f.close();
    if (!f) {
        if (error)
            *error = "PCM write failed";
        return false;
    }
    frameCount_ += newFrames;
    return true;
}
bool M5PcmStore::beginAccumulation() {
    if (!valid_ || finalized_ || frameCount_ != 0 || config_.endSample == config_.startSample)
        return false;
    const auto frames = static_cast<std::uint64_t>(config_.endSample - config_.startSample);
    std::uint64_t payload = 0, bytes = 0;
    if (!multiply(frames, config_.channels * std::uint64_t{sizeof(float)}, payload) ||
        !add(kHeader, payload, bytes))
        return false;
    std::error_code error;
    std::filesystem::resize_file(path_.c_str(), bytes, error);
    if (error)
        return false;
    frameCount_ = frames;
    return true;
}

bool M5PcmStore::accumulate(std::int64_t start, std::span<const float> data,
                            std::span<float> scratch) {
    if (!valid_ || finalized_ || start < config_.startSample || start >= config_.endSample ||
        data.empty() || data.size() % config_.channels != 0 || scratch.size() < data.size())
        return false;
    const auto first = static_cast<std::uint64_t>(start - config_.startSample);
    if (first >= frameCount_ || data.size() / config_.channels > frameCount_ - first)
        return false;
    const auto offset = kHeader + first * config_.channels * sizeof(float);
    const auto bytes = static_cast<std::streamsize>(data.size_bytes());
    std::fstream file(path_.c_str(), std::ios::binary | std::ios::in | std::ios::out);
    if (!file.seekg(offset).read(reinterpret_cast<char *>(scratch.data()), bytes))
        return false;
    for (std::size_t i = 0; i < data.size(); ++i) {
        scratch[i] += data[i];
        if (!std::isfinite(scratch[i]))
            return false;
    }
    file.seekp(offset).write(reinterpret_cast<const char *>(scratch.data()), bytes);
    file.close();
    return static_cast<bool>(file);
}

bool M5PcmStore::finalize(std::string *error) {
    if (!valid_ || finalized_) {
        if (error)
            *error = "invalid PCM state";
        return false;
    }
    std::fstream f(path_.c_str(), std::ios::binary | std::ios::in | std::ios::out);
    f.seekp(155);
    f.write(reinterpret_cast<const char *>(&frameCount_), sizeof(frameCount_));
    f.close();
    std::error_code sizeError;
    if (!f || std::filesystem::file_size(path_.c_str(), sizeError) != serializedBytes() ||
        sizeError) {
        if (error)
            *error = "PCM finalize failed";
        return false;
    }
    finalized_ = true;
    return true;
}
M5CacheStatus M5PcmStore::read(std::int64_t start, std::span<float> out,
                               const M5RenderIdentity &expected) const noexcept {
    if (!valid_ || !finalized_ || !(expected == config_.identity))
        return M5CacheStatus::Stale;
    if (out.empty() || out.size() % config_.channels != 0 || start < config_.startSample ||
        start >= config_.endSample)
        return M5CacheStatus::Missing;
    const auto frames = out.size() / config_.channels;
    const auto relative = static_cast<std::uint64_t>(start - config_.startSample);
    if (relative > frameCount_ || frames > frameCount_ - relative)
        return M5CacheStatus::Missing;
    std::ifstream f(path_.c_str(), std::ios::binary);
    const auto offset = kHeader + relative * config_.channels * sizeof(float);
    if (offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max()))
        return M5CacheStatus::Invalid;
    f.seekg(static_cast<std::streamoff>(offset));
    if (!f.read(reinterpret_cast<char *>(out.data()),
                static_cast<std::streamsize>(out.size_bytes())))
        return M5CacheStatus::Invalid;
    return M5CacheStatus::Ready;
}
std::uint64_t M5PcmStore::serializedBytes() const noexcept {
    std::uint64_t samples = 0;
    if (!multiply(frameCount_, config_.channels, samples))
        return std::numeric_limits<std::uint64_t>::max();
    std::uint64_t bytes = 0;
    if (!multiply(samples, sizeof(float), bytes) || !add(kHeader, bytes, bytes))
        return std::numeric_limits<std::uint64_t>::max();
    return bytes;
}

bool M5Quota::reserve(std::uint64_t bytes) noexcept {
    if (used_ > limit_ || bytes > limit_ - used_)
        return false;
    used_ += bytes;
    return true;
}
void M5Quota::release(std::uint64_t bytes) noexcept { used_ = bytes >= used_ ? 0 : used_ - bytes; }

M5DiskReservation::Ledger::~Ledger() {
    for (const auto &root : reconciledRoots_)
        ::close(root.lockFd);
}

bool M5DiskReservation::Ledger::reconcile(const std::filesystem::path &root) try {
    const std::lock_guard rootsLock(rootsMutex_);
    const M5MetadataAllocator<char> allocator{reconciledRoots_.get_allocator()};
    if (!allocator.accounted())
        return false;
    std::error_code error;
    const auto absolute = std::filesystem::absolute(root, error);
    if (error)
        return false;
    const auto normalized = std::filesystem::weakly_canonical(absolute, error);
    if (error)
        return false;
    const auto &native = normalized.native();
    if (std::ranges::any_of(reconciledRoots_, [&](const CacheRoot &entry) {
            return std::string_view{entry.path} == native;
        }))
        return true;

    std::filesystem::create_directories(normalized, error);
    if (error)
        return false;
    // The same cache cannot be reconciled while another process owns live stores.
    struct RootLock {
        int fd;
        ~RootLock() {
            if (fd >= 0)
                ::close(fd);
        }
    } lease{::open(normalized.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW)};
    if (lease.fd < 0 || ::flock(lease.fd, LOCK_EX | LOCK_NB) != 0)
        return false;
    std::vector<std::shared_ptr<Cleanup>, M5MetadataAllocator<std::shared_ptr<Cleanup>>> stale{
        M5MetadataAllocator<std::shared_ptr<Cleanup>>{allocator}};
    std::uint64_t bytes = 0;
    for (auto it = std::filesystem::directory_iterator(normalized, error);
         !error && it != std::filesystem::directory_iterator{}; it.increment(error)) {
        const auto name = it->path().filename().native();
        // Only preparation directories are owned by this cache ledger.
        if (name.find(".prep.") == std::string::npos)
            continue;
        if (!std::filesystem::is_directory(it->symlink_status(error)))
            continue;
        auto entry = std::allocate_shared<Cleanup>(allocator);
        const auto &path = it->path().native();
        entry->path = M5CachePath(path.begin(), path.end(), allocator);
        for (auto file = std::filesystem::recursive_directory_iterator(it->path(), error);
             !error && file != std::filesystem::recursive_directory_iterator{};
             file.increment(error)) {
            if (!std::filesystem::is_regular_file(file->symlink_status(error)))
                continue;
            const auto size = file->file_size(error);
            if (error || !add(entry->bytes, size, entry->bytes))
                return false;
        }
        if (error || !add(bytes, entry->bytes, bytes))
            return false;
        stale.push_back(std::move(entry));
    }
    if (error)
        return false;

    M5_PREPARATION_MEMORY(Metadata);
    M5CachePath storedPath(native.begin(), native.end(), allocator);
    auto used = used_.load();
    do {
        if (bytes > std::numeric_limits<std::uint64_t>::max() - used)
            return false;
    } while (!used_.compare_exchange_weak(used, used + bytes));
    try {
        // Capacity and path storage stay charged to this ledger. If the vector
        // cannot grow, neither the directory lease nor stale charges commit.
        reconciledRoots_.push_back({std::move(storedPath), lease.fd});
    } catch (...) {
        used_.fetch_sub(bytes);
        throw;
    }
    lease.fd = -1;
    for (auto &entry : stale)
        enqueueCleanup(std::move(entry));
    return true;
} catch (const std::bad_alloc &) {
    return false;
}

std::shared_ptr<const M5DiskReservation>
M5DiskReservation::acquire(const std::shared_ptr<Ledger> &ledger, std::uint64_t bytes,
                           std::uint64_t limit, M5MetadataAllocator<char> allocator) {
    ledger->retryCleanup();
    auto reservation = std::allocate_shared<M5DiskReservation>(
        allocator, ConstructionKey{}, ledger, std::allocate_shared<Cleanup>(allocator));
    auto used = ledger->used_.load();
    do {
        if (used > limit || bytes > limit - used)
            return {};
    } while (!ledger->used_.compare_exchange_weak(used, used + bytes));
    reservation->cleanup_->bytes = bytes;
    return reservation;
}

void M5DiskReservation::deferCleanup(M5CachePath path) const noexcept {
    cleanup_->path = std::move(path);
}

void M5DiskReservation::releaseRemovedBytes(std::uint64_t bytes) const noexcept {
    auto &reserved = cleanup_->bytes;
    // A worker can be given a reservation by an external coordinator. Keep its
    // remaining charge intact if the proposed reduction exceeds that reservation.
    if (bytes > reserved)
        return;
    reserved -= bytes;
    ledger_->used_.fetch_sub(bytes);
}

M5DiskReservation::~M5DiskReservation() {
    if (cleanup_->path.empty()) {
        ledger_->used_.fetch_sub(cleanup_->bytes);
        return;
    }
    ledger_->enqueueCleanup(std::move(cleanup_));
}

void M5DiskReservation::Ledger::enqueueCleanup(std::shared_ptr<Cleanup> cleanup) noexcept {
    const std::lock_guard lock(mutex_);
    auto *tail = cleanup.get();
    if (last_)
        last_->next = std::move(cleanup);
    else
        pending_ = std::move(cleanup);
    last_ = tail;
}

void M5DiskReservation::Ledger::retryCleanup() {
    // Retry one directory per admission and rotate failures so one path cannot starve the rest.
    std::shared_ptr<Cleanup> next;
    {
        const std::lock_guard lock(mutex_);
        if (!pending_)
            return;
        next = std::move(pending_);
        pending_ = std::move(next->next);
        if (!pending_)
            last_ = nullptr;
    }
    std::error_code error;
    try {
        std::filesystem::remove_all(next->path.c_str(), error);
    } catch (...) {
        enqueueCleanup(std::move(next));
        throw;
    }
    if (error) {
        enqueueCleanup(std::move(next));
        return;
    }
    used_.fetch_sub(next->bytes);
}

M5CacheTransaction::~M5CacheTransaction() {
    if (valid_ && !committed_)
        cancel();
}
M5CacheTransaction::M5CacheTransaction(M5CacheTransaction &&other) noexcept
    : tempPath_(std::move(other.tempPath_)), finalPath_(std::move(other.finalPath_)),
      pcmPath_(std::move(other.pcmPath_)), modulationPath_(std::move(other.modulationPath_)),
      harmonicPath_(std::move(other.harmonicPath_)), identity_(other.identity_),
      quota_(other.quota_), reservationBytes_(other.reservationBytes_),
      requiredStreams_(other.requiredStreams_), valid_(other.valid_), committed_(other.committed_),
      reservationReleased_(other.reservationReleased_) {
    other.valid_ = false;
}
M5CacheTransaction &M5CacheTransaction::operator=(M5CacheTransaction &&other) noexcept {
    if (this != &other) {
        if (valid_ && !committed_)
            cancel();
        tempPath_ = std::move(other.tempPath_);
        finalPath_ = std::move(other.finalPath_);
        pcmPath_ = std::move(other.pcmPath_);
        modulationPath_ = std::move(other.modulationPath_);
        harmonicPath_ = std::move(other.harmonicPath_);
        identity_ = other.identity_;
        quota_ = other.quota_;
        reservationBytes_ = other.reservationBytes_;
        requiredStreams_ = other.requiredStreams_;
        valid_ = other.valid_;
        committed_ = other.committed_;
        reservationReleased_ = other.reservationReleased_;
        other.valid_ = false;
    }
    return *this;
}
M5CacheTransaction M5CacheTransaction::begin(const std::filesystem::path &root,
                                             const std::string &bundleName,
                                             const M5RenderIdentity &identity,
                                             std::uint32_t requiredStreams, M5Quota &quota,
                                             std::uint64_t reservationBytes, std::string *error) {
    M5CacheTransaction result;
    result.identity_ = identity;
    result.requiredStreams_ = requiredStreams;
    result.quota_ = &quota;
    result.reservationBytes_ = reservationBytes;
    if (!identity.valid() || requiredStreams == 0 || bundleName.empty() ||
        !quota.reserve(reservationBytes)) {
        if (error)
            *error = "invalid transaction or quota";
        return result;
    }
    result.reservationReleased_ = false;
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    if (ec) {
        quota.release(reservationBytes);
        result.reservationReleased_ = true;
        if (error)
            *error = "cannot create cache root";
        return result;
    }
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    result.finalPath_ = root / bundleName;
    result.tempPath_ =
        root / (bundleName + ".tmp." + std::to_string(::getpid()) + "." + std::to_string(nonce));
    std::filesystem::create_directory(result.tempPath_, ec);
    if (ec) {
        quota.release(reservationBytes);
        result.reservationReleased_ = true;
        if (error)
            *error = "cannot create temporary bundle";
        return result;
    }
    result.pcmPath_ = result.tempPath_ / "pcm.bin";
    result.modulationPath_ = result.tempPath_ / "modulation.bin";
    result.harmonicPath_ = result.tempPath_ / "harmonic.bin";
    result.valid_ = true;
    return result;
}
void M5CacheTransaction::cancel() noexcept {
    if (!valid_)
        return;
    std::error_code ec;
    std::filesystem::remove_all(tempPath_, ec);
    if (quota_ != nullptr && !reservationReleased_) {
        quota_->release(reservationBytes_);
        reservationReleased_ = true;
    }
    valid_ = false;
}
bool M5CacheTransaction::commit(std::string *error) {
    if (!valid_ || committed_) {
        if (error)
            *error = "invalid transaction state";
        return false;
    }
    M5CacheManifest manifest;
    manifest.identity = identity_;
    manifest.requiredStreams = requiredStreams_;
    manifest.startSample = identity_.startSample;
    manifest.endSample = identity_.endSample;
    if ((requiredStreams_ & M5PcmStream) != 0) {
        auto pcm = M5PcmStore::open(pcmPath_, error);
        if (!pcm.valid() || !pcm.finalized() || pcm.config().identity != identity_) {
            if (error && error->empty())
                *error = "invalid PCM stream";
            cancel();
            return false;
        }
        manifest.completedStreams |= M5PcmStream;
        manifest.pcmFrames = pcm.frameCount();
    }
    if ((requiredStreams_ & M5ModulationStream) != 0) {
        auto timeline = M5TimelineStore::open(modulationPath_, error);
        if (!timeline.valid() || !timeline.finalized() || !timeline.isModulation() ||
            timeline.revision() != identity_.modulation ||
            timeline.config().sampleRate != identity_.sampleRate ||
            timeline.config().sourceLength != identity_.endSample - identity_.startSample) {
            if (error && error->empty())
                *error = "invalid modulation stream";
            cancel();
            return false;
        }
        manifest.completedStreams |= M5ModulationStream;
        manifest.modulationFrames = timeline.frameCount();
    }
    if ((requiredStreams_ & M5HarmonicStream) != 0) {
        auto timeline = M5TimelineStore::open(harmonicPath_, error);
        if (!timeline.valid() || !timeline.finalized() || timeline.isModulation() ||
            timeline.revision() != identity_.harmonic ||
            timeline.config().sampleRate != identity_.sampleRate ||
            timeline.config().sourceLength != identity_.endSample - identity_.startSample) {
            if (error && error->empty())
                *error = "invalid harmonic stream";
            cancel();
            return false;
        }
        manifest.completedStreams |= M5HarmonicStream;
        manifest.harmonicFrames = timeline.frameCount();
    }
    if (manifest.completedStreams != manifest.requiredStreams) {
        if (error)
            *error = "required stream missing";
        cancel();
        return false;
    }
    const auto manifestPath = tempPath_ / "manifest.bin";
    std::ofstream file(manifestPath, std::ios::binary | std::ios::trunc);
    if (!file) {
        if (error)
            *error = "manifest create failed";
        cancel();
        return false;
    }
    file.write(kManifestMagic, sizeof(kManifestMagic) - 1);
    put(file, kManifestVersion);
    writeIdentity(file, manifest.identity);
    put(file, manifest.requiredStreams);
    put(file, manifest.completedStreams);
    put(file, manifest.startSample);
    put(file, manifest.endSample);
    put(file, manifest.pcmFrames);
    put(file, manifest.modulationFrames);
    put(file, manifest.harmonicFrames);
    file.flush();
    if (!file) {
        if (error)
            *error = "manifest write failed";
        cancel();
        return false;
    }
    std::error_code ec;
    if (std::filesystem::exists(finalPath_)) {
        if (error)
            *error = "bundle name already published";
        cancel();
        return false;
    }
    std::filesystem::rename(tempPath_, finalPath_, ec);
    if (ec) {
        if (error)
            *error = "bundle publication failed";
        cancel();
        return false;
    }
    committed_ = true;
    valid_ = true;
    return true;
}
bool M5CacheTransaction::commitIfCurrent(const M5RenderIdentity &current, std::string *error) {
    if (!(current == identity_)) {
        if (error)
            *error = "superseded render request";
        cancel();
        return false;
    }
    return commit(error);
}
bool M5CacheTransaction::readReady(const std::filesystem::path &bundlePath,
                                   const M5RenderIdentity &expected, M5CacheManifest *manifest,
                                   std::string *error) {
    if (manifest == nullptr || !expected.valid()) {
        if (error)
            *error = "invalid manifest request";
        return false;
    }
    std::ifstream file(bundlePath / "manifest.bin", std::ios::binary);
    char magic[sizeof(kManifestMagic) - 1]{};
    std::uint32_t version = 0;
    if (!file.read(magic, sizeof(magic)) ||
        std::memcmp(magic, kManifestMagic, sizeof(magic)) != 0 || !get(file, version) ||
        version != kManifestVersion || !readIdentity(file, manifest->identity) ||
        !get(file, manifest->requiredStreams) || !get(file, manifest->completedStreams) ||
        !get(file, manifest->startSample) || !get(file, manifest->endSample) ||
        !get(file, manifest->pcmFrames) || !get(file, manifest->modulationFrames) ||
        !get(file, manifest->harmonicFrames) || manifest->identity != expected ||
        manifest->completedStreams != manifest->requiredStreams ||
        manifest->startSample != expected.startSample ||
        manifest->endSample != expected.endSample) {
        if (error)
            *error = "invalid bundle manifest";
        return false;
    }
    manifest->version = version;
    if ((manifest->requiredStreams &
         ~std::uint32_t{M5PcmStream | M5ModulationStream | M5HarmonicStream}) != 0) {
        if (error)
            *error = "unknown required stream";
        return false;
    }
    if ((manifest->requiredStreams & M5PcmStream) != 0) {
        auto pcm = M5PcmStore::open(bundlePath / "pcm.bin", error);
        if (!pcm.valid() || pcm.config().identity != expected ||
            pcm.frameCount() != manifest->pcmFrames)
            return false;
    }
    if ((manifest->requiredStreams & M5ModulationStream) != 0) {
        auto timeline = M5TimelineStore::open(bundlePath / "modulation.bin", error);
        if (!timeline.valid() || !timeline.isModulation() ||
            timeline.revision() != expected.modulation ||
            timeline.config().sampleRate != expected.sampleRate ||
            timeline.config().sourceLength != expected.endSample - expected.startSample ||
            timeline.frameCount() != manifest->modulationFrames)
            return false;
    }
    if ((manifest->requiredStreams & M5HarmonicStream) != 0) {
        auto timeline = M5TimelineStore::open(bundlePath / "harmonic.bin", error);
        if (!timeline.valid() || timeline.isModulation() ||
            timeline.revision() != expected.harmonic ||
            timeline.config().sampleRate != expected.sampleRate ||
            timeline.config().sourceLength != expected.endSample - expected.startSample ||
            timeline.frameCount() != manifest->harmonicFrames)
            return false;
    }
    return true;
}
} // namespace dsp::m5
