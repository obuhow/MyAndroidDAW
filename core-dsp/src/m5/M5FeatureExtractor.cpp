#include "dsp/m5/M5FeatureExtractor.h"

#include "M5PreparationMemoryScope.h"

#include "dsp/PitchTracker.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

namespace dsp::m5 {

namespace {

constexpr double kPi = 3.14159265358979323846264338327950288;

// Radix-2 FFT (in place). n power of two.
void radix2Fft(std::vector<std::complex<double>> &data) noexcept {
    const std::size_t n = data.size();
    if (n <= 1)
        return;
    std::size_t j = 0;
    for (std::size_t i = 1; i < n; ++i) {
        std::size_t bit = n >> 1;
        while ((j & bit) != 0) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j)
            std::swap(data[i], data[j]);
    }
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double angle = -2.0 * kPi / static_cast<double>(len);
        const std::complex<double> wlen(std::cos(angle), std::sin(angle));
        for (std::size_t i = 0; i < n; i += len) {
            std::complex<double> w(1.0, 0.0);
            for (std::size_t k = 0; k < len / 2; ++k) {
                const std::complex<double> u = data[i + k];
                const std::complex<double> v = data[i + k + len / 2] * w;
                data[i + k] = u + v;
                data[i + k + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
}

float clampf(float v, float lo, float hi) noexcept {
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}
double clampd(double v, double lo, double hi) noexcept {
    if (v < lo)
        return lo;
    if (v > hi)
        return hi;
    return v;
}

bool validConfig(const M5FeatureExtractor::Config &cfg) {
    if (cfg.sampleRate != 48000)
        return false;
    if (cfg.windowSize != 2048)
        return false;
    if (cfg.hopSize != 512)
        return false;
    if (cfg.minFreqHz <= 0.0f)
        return false;
    if (cfg.maxFreqHz <= cfg.minFreqHz)
        return false;
    if (cfg.pitchConfidenceThreshold < 0.0f || cfg.pitchConfidenceThreshold > 1.0f)
        return false;
    if (cfg.silenceRmsThreshold < 0.0f)
        return false;
    return true;
}

} // namespace

M5FeatureExtractor::M5FeatureExtractor() : M5FeatureExtractor(Config{}) {}

M5FeatureExtractor::M5FeatureExtractor(const Config &cfg) {
    cfg_ = cfg;
    if (!validConfig(cfg_)) {
        valid_ = false;
        error_ = "invalid configuration";
        // reset to defaults? keep
        return;
    }
    valid_ = true;
    error_.clear();
}

struct M5FeatureExtractor::IncrementalSession::Impl {
    const M5FeatureExtractor::Config cfg;
    std::uint64_t revision = 0;
    std::int64_t sourceStart = 0;
    std::int64_t sourceLength = 0;
    std::int64_t nextInput = 0;
    std::int64_t windowStart = 0;
    std::size_t count = 0;
    std::vector<float> lead;
    std::vector<float> aggregate;
    bool leadPresent = false;
    bool prepared = false;
    bool failed = false;

    explicit Impl(const Config &configuration) : cfg(configuration) {
        lead.resize(static_cast<std::size_t>(cfg.windowSize));
        aggregate.resize(static_cast<std::size_t>(cfg.windowSize));
    }
};

M5FeatureExtractor::IncrementalSession::IncrementalSession(const M5FeatureExtractor &owner)
    : impl_(std::make_unique<Impl>(owner.config())) {}

M5FeatureExtractor::IncrementalSession::~IncrementalSession() = default;
M5FeatureExtractor::IncrementalSession::IncrementalSession(IncrementalSession &&) noexcept =
    default;
M5FeatureExtractor::IncrementalSession &
M5FeatureExtractor::IncrementalSession::operator=(IncrementalSession &&) noexcept = default;

bool M5FeatureExtractor::IncrementalSession::prepare(std::uint64_t revision,
                                                     std::int64_t sourceStart,
                                                     std::int64_t sourceLength) {
    if (!impl_ || !validConfig(impl_->cfg) || revision == 0 || sourceStart < 0 || sourceLength < 0)
        return false;
    impl_->revision = revision;
    impl_->sourceStart = sourceStart;
    impl_->sourceLength = sourceLength;
    impl_->nextInput = sourceStart;
    impl_->windowStart = sourceStart;
    impl_->count = 0;
    impl_->leadPresent = false;
    impl_->prepared = true;
    impl_->failed = false;
    return true;
}

bool M5FeatureExtractor::IncrementalSession::consume(std::int64_t absoluteStart,
                                                     std::span<const float> lead,
                                                     std::span<const float> aggregate,
                                                     void *context, FrameSink sink) {
    if (!impl_ || !impl_->prepared || impl_->failed || sink == nullptr ||
        absoluteStart != impl_->nextInput || absoluteStart < impl_->sourceStart)
        return false;
    if (impl_->nextInput != impl_->sourceStart && impl_->leadPresent != !lead.empty())
        return false;
    if (!lead.empty() && lead.size() != aggregate.size())
        return false;
    if (absoluteStart - impl_->sourceStart + static_cast<std::int64_t>(aggregate.size()) >
        impl_->sourceLength)
        return false;
    if (!lead.empty())
        impl_->leadPresent = true;
    const auto window = static_cast<std::size_t>(impl_->cfg.windowSize);
    const auto hop = static_cast<std::size_t>(impl_->cfg.hopSize);
    for (std::size_t i = 0; i < aggregate.size(); ++i) {
        if (impl_->count == window) {
            std::move(impl_->aggregate.begin() + hop, impl_->aggregate.end(),
                      impl_->aggregate.begin());
            if (impl_->leadPresent)
                std::move(impl_->lead.begin() + hop, impl_->lead.end(), impl_->lead.begin());
            impl_->count -= hop;
            impl_->windowStart += static_cast<std::int64_t>(hop);
        }
        const auto position = impl_->count++;
        const float aggregateValue = std::isfinite(aggregate[i]) ? aggregate[i] : 0.0f;
        impl_->aggregate[position] = aggregateValue;
        if (impl_->leadPresent) {
            const float leadValue = lead.empty() || !std::isfinite(lead[i]) ? 0.0f : lead[i];
            impl_->lead[position] = leadValue;
        }
        if (impl_->count != window)
            continue;
        M5FeatureExtractor extractor(impl_->cfg);
        const auto result =
            extractor.tryExtract(impl_->revision, impl_->leadPresent ? impl_->lead.data() : nullptr,
                                 window, impl_->aggregate.data(), window, sizeof(ModulationFrame));
        if (!result.ok || result.timeline.frameCount() != 1)
            return impl_->failed = true;
        auto frame = result.timeline.frame(0);
        frame.frameIndex = impl_->windowStart + static_cast<std::int64_t>(window);
        frame.revision = impl_->revision;
        if (!sink(context, frame))
            return impl_->failed = true;
    }
    impl_->nextInput = absoluteStart + static_cast<std::int64_t>(aggregate.size());
    return true;
}

bool M5FeatureExtractor::IncrementalSession::finish(void *, FrameSink) {
    return impl_ != nullptr && impl_->prepared && !impl_->failed;
}

void M5FeatureExtractor::IncrementalSession::reset() noexcept {
    if (impl_) {
        impl_->prepared = false;
        impl_->failed = false;
        impl_->count = 0;
    }
}

std::uint64_t M5FeatureExtractor::IncrementalSession::revision() const noexcept {
    return impl_ ? impl_->revision : 0;
}

std::int64_t M5FeatureExtractor::IncrementalSession::sourceRange() const noexcept {
    return impl_ ? impl_->sourceLength : 0;
}

AnalysisResult M5FeatureExtractor::tryExtract(std::uint64_t revision, const float *leadPcm,
                                              std::size_t leadCount, const float *aggregatePcm,
                                              std::size_t aggregateCount,
                                              std::size_t storageBudgetBytes) const {
    AnalysisResult result;
    if (!valid_) {
        result.ok = false;
        result.error = error_.empty() ? "invalid configuration" : error_;
        return result;
    }
    if (revision == 0) {
        result.ok = false;
        result.error = "revision zero";
        return result;
    }

    // Determine L and lead presence.
    const float *agg = aggregatePcm;
    std::size_t L = aggregateCount;
    bool leadPresent = (leadPcm != nullptr);

    // If aggregate absent but count 0 => empty timeline allowed.
    if (agg == nullptr && L != 0) {
        result.ok = false;
        result.error = "null aggregate";
        return result;
    }
    if (leadPresent && leadCount != L && leadCount != 0) {
        // allow leadCount 0 meaning absent? but leadPresent true contradictory; handle
        if (leadCount != L) {
            result.ok = false;
            result.error = "inconsistent lengths";
            return result;
        }
    }
    if (!leadPresent) {
        // absent lead: leadCount ignored
    } else {
        if (leadCount != L) {
            result.ok = false;
            result.error = "inconsistent lengths";
            return result;
        }
    }

    if (L > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())) {
        result.ok = false;
        result.error = "overflow";
        return result;
    }
    std::int64_t L64 = static_cast<std::int64_t>(L);

    const int32_t N = cfg_.windowSize;
    const int32_t H = cfg_.hopSize;
    const int32_t sr = cfg_.sampleRate;

    // Frame count
    std::int64_t frameCount = 0;
    if (L64 >= N) {
        frameCount = 1 + (L64 - N) / H;
    }
    if (frameCount < 0) {
        result.ok = false;
        result.error = "frame count";
        return result;
    }

    // Budget check
    // checked budget
    if (frameCount > 0 && (storageBudgetBytes / static_cast<std::size_t>(sizeof(ModulationFrame))) <
                              static_cast<std::size_t>(frameCount)) {
        result.ok = false;
        result.error = "storage budget";
        return result;
    }

    // Sanitize aggregate into scratch (double not needed; float ok but accumulators double)
    std::vector<float> aggScratch;
    if (agg != nullptr && L > 0) {
        aggScratch.resize(L);
        for (std::size_t i = 0; i < L; ++i) {
            float v = agg[i];
            if (!std::isfinite(v))
                v = 0.0f;
            aggScratch[i] = v;
        }
    } else {
        aggScratch.assign(L, 0.0f);
    }

    std::vector<float> leadScratch;
    if (leadPresent && L > 0) {
        leadScratch.resize(L);
        for (std::size_t i = 0; i < L; ++i) {
            float v = leadPcm[i];
            if (!std::isfinite(v))
                v = 0.0f;
            leadScratch[i] = v;
        }
    }

    // PitchTracker on lead if present
    std::vector<PitchTracker::Result> pitchResults;
    if (leadPresent && L > 0) {
        PitchTracker::Config pcfg;
        pcfg.algo = PitchTracker::Algorithm::MPM;
        pcfg.sampleRate = sr;
        pcfg.frameSize = N;
        pcfg.hopSize = H;
        pcfg.minFreqHz = cfg_.minFreqHz;
        pcfg.maxFreqHz = cfg_.maxFreqHz;
        pcfg.confidenceThreshold = cfg_.pitchConfidenceThreshold;
        pcfg.silenceRmsThreshold = cfg_.silenceRmsThreshold;
        pcfg.medianSmooth3 = false;
        PitchTracker pt(pcfg);
        pitchResults = pt.processOffline(leadScratch.empty() ? nullptr : leadScratch.data(),
                                         static_cast<std::int64_t>(L));
    }

    // Build frames
    std::vector<ModulationFrame> frames;
    frames.reserve(static_cast<std::size_t>(frameCount));

    for (std::int64_t i = 0; i < frameCount; ++i) {
        ModulationFrame mf = ModulationFrame::neutral();
        mf.revision = revision;
        long long ts =
            static_cast<long long>(N) + static_cast<long long>(i) * static_cast<long long>(H);
        mf.frameIndex = static_cast<std::int64_t>(ts);

        std::size_t start = static_cast<std::size_t>(i) * static_cast<std::size_t>(H);

        // Aggregate RMS
        double sumSq = 0.0;
        for (int k = 0; k < N; ++k) {
            double x = aggScratch[start + static_cast<std::size_t>(k)];
            sumSq += x * x;
        }
        double rms = std::sqrt(sumSq / static_cast<double>(N));
        if (!std::isfinite(rms))
            rms = 0.0;
        float env = static_cast<float>(rms);
        if (env < 0.0f)
            env = 0.0f;
        if (env > 1.0f)
            env = 1.0f;
        mf.vocalEnvelope = env;
        double rmsDb = 20.0 * std::log10(std::max(rms, 1e-6));
        if (!std::isfinite(rmsDb))
            rmsDb = -120.0;
        mf.vocalRmsDb = static_cast<float>(rmsDb);
        mf.validFlags |= ModulationFrame::ValidEnvelope;

        // Lead features
        bool pitchValidThis = false;
        float freqHz = 0.0f;
        float confNorm = 0.0f;
        if (leadPresent && L > 0) {
            // lead RMS
            double leadSumSq = 0.0;
            for (int k = 0; k < N; ++k) {
                double x = leadScratch[start + static_cast<std::size_t>(k)];
                leadSumSq += x * x;
            }
            double leadRms = std::sqrt(leadSumSq / static_cast<double>(N));

            // Pitch from PitchTracker result i
            if (i < (std::int64_t)pitchResults.size()) {
                const auto &pr = pitchResults[static_cast<std::size_t>(i)];
                // validity
                bool voiced = pr.voiced;
                float f = pr.freqHz;
                float conf = pr.confidence;
                // normalize conf
                if (!std::isfinite(conf))
                    conf = 0.0f;
                conf = clampf(conf, 0.0f, 1.0f);
                bool freqOk = std::isfinite(f) && f >= cfg_.minFreqHz && f <= cfg_.maxFreqHz;
                bool confOk = conf >= cfg_.pitchConfidenceThreshold;
                bool rmsOk = leadRms >= static_cast<double>(cfg_.silenceRmsThreshold);
                if (rmsOk && voiced && freqOk && confOk) {
                    pitchValidThis = true;
                    freqHz = f;
                    confNorm = conf;
                    // compute midi/cents in double
                    double p = 69.0 + 12.0 * std::log2(static_cast<double>(f) / 440.0);
                    std::int32_t note = static_cast<std::int32_t>(std::floor(p + 0.5));
                    double cents = 100.0 * (p - static_cast<double>(note));
                    mf.freqHz = f;
                    mf.midiNote = note;
                    mf.centsDeviation = static_cast<float>(cents);
                    mf.pitchConfidence = confNorm;
                    mf.voiced = true;
                    mf.validFlags |= ModulationFrame::ValidPitch;
                }
            }

            if (!pitchValidThis) {
                mf.freqHz = 0.0f;
                mf.midiNote = -1;
                mf.centsDeviation = 0.0f;
                mf.pitchConfidence = 0.0f;
                mf.voiced = false;
            }

            // Spectral features
            if (leadRms >= static_cast<double>(cfg_.silenceRmsThreshold)) {
                M5_PREPARATION_MEMORY(SpectralScratch);
                // compute mean
                double mean = 0.0;
                for (int k = 0; k < N; ++k) {
                    mean += leadScratch[start + static_cast<std::size_t>(k)];
                }
                mean /= static_cast<double>(N);

                // window
                std::vector<std::complex<double>> data(static_cast<std::size_t>(N),
                                                       std::complex<double>(0.0, 0.0));
                for (int n = 0; n < N; ++n) {
                    double x = leadScratch[start + static_cast<std::size_t>(n)] - mean;
                    double w = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(n) /
                                                    static_cast<double>(N - 1));
                    data[static_cast<std::size_t>(n)] = std::complex<double>(x * w, 0.0);
                }
                radix2Fft(data);

                const int half = N / 2;
                std::vector<double> P(static_cast<std::size_t>(half + 1), 0.0);
                // positive bins k=1..half
                for (int k = 1; k <= half; ++k) {
                    double mag2 = std::norm(data[static_cast<std::size_t>(k)]);
                    double pk = mag2 / (static_cast<double>(N) * static_cast<double>(N));
                    if (k != half) {
                        pk *= 2.0;
                    }
                    if (!std::isfinite(pk) || pk < 0.0)
                        pk = 0.0;
                    P[static_cast<std::size_t>(k)] = pk;
                }
                // denominator sum k=1..half
                double denom = 0.0;
                for (int k = 1; k <= half; ++k) {
                    denom += P[static_cast<std::size_t>(k)];
                }
                if (denom > 0.0 && std::isfinite(denom)) {
                    // centroid
                    double num = 0.0;
                    for (int k = 1; k <= half; ++k) {
                        double fbin = static_cast<double>(k) * static_cast<double>(sr) /
                                      static_cast<double>(N);
                        num += fbin * P[static_cast<std::size_t>(k)];
                    }
                    double centroid = num / denom;
                    if (!std::isfinite(centroid))
                        centroid = 0.0;
                    if (centroid < 0.0)
                        centroid = 0.0;
                    if (centroid > static_cast<double>(sr) / 2.0)
                        centroid = static_cast<double>(sr) / 2.0;

                    // flatness
                    const double eps = 1e-20;
                    double sumLog = 0.0;
                    double sumP = 0.0;
                    int cnt = 0;
                    for (int k = 1; k <= half; ++k) {
                        double pk = std::max(P[static_cast<std::size_t>(k)], eps);
                        sumLog += std::log(pk);
                        sumP += pk;
                        ++cnt;
                    }
                    double flatness = 0.0;
                    if (cnt > 0 && sumP > 0.0) {
                        double meanLog = sumLog / static_cast<double>(cnt);
                        double meanP = sumP / static_cast<double>(cnt);
                        flatness = std::exp(meanLog) / meanP;
                        flatness = clampd(flatness, 0.0, 1.0);
                    }
                    if (!std::isfinite(flatness))
                        flatness = 0.0;

                    mf.spectralCentroidHz = static_cast<float>(centroid);
                    mf.spectralFlatness = static_cast<float>(flatness);
                    mf.validFlags |= ModulationFrame::ValidSpectral;
                }
            }

            // HNR if pitch valid
            if (pitchValidThis) {
                // mean-removed unwindowed window
                double mean = 0.0;
                for (int k = 0; k < N; ++k) {
                    mean += leadScratch[start + static_cast<std::size_t>(k)];
                }
                mean /= static_cast<double>(N);
                std::vector<double> y(static_cast<std::size_t>(N));
                for (int k = 0; k < N; ++k) {
                    y[static_cast<std::size_t>(k)] =
                        static_cast<double>(leadScratch[start + static_cast<std::size_t>(k)]) -
                        mean;
                }

                double f0 = static_cast<double>(freqHz);
                double tau = static_cast<double>(sr) / f0;
                int l = static_cast<int>(std::floor(tau));
                double alpha = tau - static_cast<double>(l);

                auto rhoAt = [&](int j) -> std::pair<bool, double> {
                    if (j < 1 || j >= N)
                        return {false, 0.0};
                    double s0 = 0.0, s1 = 0.0, s2 = 0.0;
                    int count = N - j;
                    if (count <= 0)
                        return {false, 0.0};
                    for (int n = 0; n < count; ++n) {
                        double a = y[static_cast<std::size_t>(n)];
                        double b = y[static_cast<std::size_t>(n + j)];
                        s0 += a * b;
                        s1 += a * a;
                        s2 += b * b;
                    }
                    double denom = std::sqrt(s1 * s2);
                    if (!std::isfinite(denom) || denom <= 0.0)
                        return {false, 0.0};
                    double r = s0 / denom;
                    if (!std::isfinite(r))
                        return {false, 0.0};
                    return {true, r};
                };

                bool okL = false, okL1 = false;
                double rhoL = 0.0, rhoL1 = 0.0;
                auto r1 = rhoAt(l);
                okL = r1.first;
                rhoL = r1.second;
                auto r2 = rhoAt(l + 1);
                okL1 = r2.first;
                rhoL1 = r2.second;

                if (okL && okL1) {
                    double r = (1.0 - alpha) * rhoL + alpha * rhoL1;
                    if (std::isfinite(r) && r > 0.0) {
                        double rSafe = clampd(r, 1e-6, 1.0 - 1e-6);
                        double hnr = 10.0 * std::log10(rSafe / (1.0 - rSafe));
                        if (!std::isfinite(hnr)) {
                            // invalid
                        } else {
                            hnr = clampd(hnr, -60.0, 60.0);
                            mf.hnrDb = static_cast<float>(hnr);
                            mf.validFlags |= ModulationFrame::ValidHnr;
                        }
                    }
                }
            }
        } else {
            // no lead: pitch/spectral/hnr remain invalid (neutral defaults already)
        }

        frames.push_back(mf);
    }

    // Validate timeline
    ModulationTimeline::Config tcfg;
    tcfg.revision = revision;
    tcfg.sampleRate = sr;
    tcfg.windowSize = N;
    tcfg.hopSize = H;
    tcfg.sourceLength = L64;
    tcfg.algorithmVersion = 1;
    tcfg.storageBudgetBytes = storageBudgetBytes;

    auto v = ModulationTimeline::validate(tcfg, frames);
    if (!v.first) {
        result.ok = false;
        result.error = v.second;
        result.timeline = ModulationTimeline{};
        return result;
    }

    result.ok = true;
    result.error.clear();
    result.timeline = ModulationTimeline(tcfg, std::move(frames));
    return result;
}

// Other tryExtract overloads
AnalysisResult M5FeatureExtractor::tryExtract(std::uint64_t revision, const float *pcm,
                                              std::size_t count,
                                              std::size_t storageBudgetBytes) const {
    return tryExtract(revision, pcm, count, pcm, count, storageBudgetBytes);
}

AnalysisResult M5FeatureExtractor::tryExtract(std::uint64_t revision,
                                              const std::vector<float> &lead,
                                              const std::vector<float> &aggregate,
                                              std::size_t storageBudgetBytes) const {
    const float *lp = lead.empty() ? nullptr : lead.data();
    const float *ap = aggregate.empty() ? nullptr : aggregate.data();
    return tryExtract(revision, lp, lead.size(), ap, aggregate.size(), storageBudgetBytes);
}

AnalysisResult M5FeatureExtractor::tryExtract(std::uint64_t revision, const std::vector<float> &pcm,
                                              std::size_t storageBudgetBytes) const {
    const float *p = pcm.empty() ? nullptr : pcm.data();
    return tryExtract(revision, p, pcm.size(), p, pcm.size(), storageBudgetBytes);
}

// extract overloads
ModulationTimeline M5FeatureExtractor::extract(std::uint64_t revision, const float *leadPcm,
                                               std::size_t leadCount, const float *aggregatePcm,
                                               std::size_t aggregateCount,
                                               std::size_t storageBudgetBytes) const {
    auto r =
        tryExtract(revision, leadPcm, leadCount, aggregatePcm, aggregateCount, storageBudgetBytes);
    if (!r.ok) {
        // return empty invalid timeline
        return ModulationTimeline{};
    }
    return std::move(r.timeline);
}

ModulationTimeline M5FeatureExtractor::extract(std::uint64_t revision, const float *pcm,
                                               std::size_t count,
                                               std::size_t storageBudgetBytes) const {
    auto r = tryExtract(revision, pcm, count, storageBudgetBytes);
    if (!r.ok)
        return ModulationTimeline{};
    return std::move(r.timeline);
}

ModulationTimeline M5FeatureExtractor::extract(std::uint64_t revision,
                                               const std::vector<float> &lead,
                                               const std::vector<float> &aggregate,
                                               std::size_t storageBudgetBytes) const {
    auto r = tryExtract(revision, lead, aggregate, storageBudgetBytes);
    if (!r.ok)
        return ModulationTimeline{};
    return std::move(r.timeline);
}

ModulationTimeline M5FeatureExtractor::extract(std::uint64_t revision,
                                               const std::vector<float> &pcm,
                                               std::size_t storageBudgetBytes) const {
    auto r = tryExtract(revision, pcm, storageBudgetBytes);
    if (!r.ok)
        return ModulationTimeline{};
    return std::move(r.timeline);
}

} // namespace dsp::m5
