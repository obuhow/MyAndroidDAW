#include "dsp/m5/VoiceMasterMicroTuner.h"

#include <algorithm>
#include <cmath>

namespace dsp::m5 {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr std::size_t kCapacity = 4096;
} // namespace

VoiceMasterMicroTuner::VoiceMasterMicroTuner(const MicroTunerConfig &cfg)
    : cfg_(cfg), control_(MicroTunerControlConfig{}) {
    // Adapt config.
    MicroTunerControlConfig cc;
    cc.sampleRate = cfg_.sampleRate;
    cc.confidenceThreshold = cfg_.confidenceThreshold;
    cc.follow = cfg_.followAmount01;
    control_.setConfig(cc);
    crossfadeCoeff_ = 0.0;
    dMin_ = 480.0;
    sweepW_ = 960.0;
    centerDelay_ = 960.0;
    nominalLatency_ =
        static_cast<std::int32_t>(std::lround(cfg_.baseDelayMs * cfg_.sampleRate / 1000.0));
    if (nominalLatency_ < 1)
        nominalLatency_ = 960;
    // use fixed design params
    dMin_ = 480.0;
    sweepW_ = 960.0;
    nominalLatency_ = 960;
    crossfadeCoeff_ = 1.0 / std::max(1.0, cfg_.crossfadeMs * cfg_.sampleRate / 1000.0);
    if (crossfadeCoeff_ <= 0.0)
        crossfadeCoeff_ = 1.0 / 960.0;
}

void VoiceMasterMicroTuner::prepare(std::int32_t maxBlockFrames) {
    maxBlockFrames_ = maxBlockFrames > 0 ? maxBlockFrames : 4096;
    capacity_ = kCapacity;
    bufL_.assign(capacity_, 0.0f);
    bufR_.assign(capacity_, 0.0f);
    tmpL_.assign(static_cast<std::size_t>(maxBlockFrames_), 0.0f);
    tmpR_.assign(static_cast<std::size_t>(maxBlockFrames_), 0.0f);
    reset();
    prepared_ = true;
}

void VoiceMasterMicroTuner::setConfig(const MicroTunerConfig &cfg) {
    cfg_ = cfg;
    MicroTunerControlConfig cc;
    cc.sampleRate = cfg_.sampleRate;
    cc.confidenceThreshold = cfg_.confidenceThreshold;
    cc.follow = cfg_.followAmount01;
    control_.setConfig(cc);
}

void VoiceMasterMicroTuner::reset() noexcept {
    control_.reset();
    std::fill(bufL_.begin(), bufL_.end(), 0.0f);
    std::fill(bufR_.begin(), bufR_.end(), 0.0f);
    writePos_ = 0;
    phi_ = 0.0;
    crossfadeAlpha_ = 0.0;
    inDual_ = false;
    hasPrevControl_ = false;
    lastRevision_ = 0;
    lastFrameIndex_ = 0;
}

void VoiceMasterMicroTuner::updateControl(const ModulationFrame &control) noexcept {
    if (!hasPrevControl_ || control.revision != lastRevision_ ||
        control.frameIndex != lastFrameIndex_) {
        control_.update(control, control.frameIndex);
        lastRevision_ = control.revision;
        lastFrameIndex_ = control.frameIndex;
        hasPrevControl_ = true;
    }
}

// Lagrange 4-point read from circular buffer at fractional delay d.
static float readTap(const std::vector<float> &buf, std::size_t writePos, std::size_t capacity,
                     double delay) noexcept {
    if (capacity == 0)
        return 0.0f;
    double pos = static_cast<double>(writePos) - delay;
    // floor
    long i = static_cast<long>(std::floor(pos));
    double f = pos - static_cast<double>(i);
    // indices
    auto idx = [&](long k) -> std::size_t {
        long v = k % static_cast<long>(capacity);
        if (v < 0)
            v += static_cast<long>(capacity);
        return static_cast<std::size_t>(v);
    };
    float y0 = buf[idx(i - 1)];
    float y1 = buf[idx(i)];
    float y2 = buf[idx(i + 1)];
    float y3 = buf[idx(i + 2)];
    // Lagrange basis for points -1,0,1,2? We used i-1..i+2 with local u=f+1.
    double u = f + 1.0;
    double L0 =
        -u * (u - 2.0) * (u - 3.0) /
        6.0; // for point 0? Let's use standard formula for 4 points 0,1,2,3 with u in [1,2].
    // Actually easier: use barycentric with nodes 0,1,2,3 and coordinate t=f (between node 1 and
    // 2?). We'll do standard 4-point Lagrange for samples at delays: Let's recompute robustly:
    double t = f; // fractional part between y1 (0) and y2 (1) in local 0..1?
    // Use known formula for cubic Lagrange interpolation between four points p0,p1,p2,p3 with t in
    // [0,1] from p1 to p2: q(t) = p1 + t*(-p0+? )... Use Lagrange basis: L0 = -t*(t-1)*(t-2)/6 L1 =
    // (t+1)*(t-1)*(t-2)/2 L2 = -(t+1)*t*(t-2)/2 L3 = (t+1)*t*(t-1)/6 where p0..p3 correspond.
    double q = static_cast<double>(y0) * (-t * (t - 1.0) * (t - 2.0) / 6.0) +
               static_cast<double>(y1) * ((t + 1.0) * (t - 1.0) * (t - 2.0) / 2.0) +
               static_cast<double>(y2) * (-(t + 1.0) * t * (t - 2.0) / 2.0) +
               static_cast<double>(y3) * ((t + 1.0) * t * (t - 1.0) / 6.0);
    (void)L0;
    (void)u;
    (void)y0;
    return static_cast<float>(q);
}

void VoiceMasterMicroTuner::process(float *left, float *right, std::int32_t frames,
                                    const ModulationFrame &control) noexcept {
    if (frames <= 0)
        return;
    if (!prepared_)
        prepare(frames);

    updateControl(control);

    const bool bypass = (cfg_.followAmount01 == 0.0f);
    const double inc = crossfadeCoeff_;

    for (std::int32_t i = 0; i < frames; ++i) {
        float xL = left[i];
        float xR = right[i];

        if (bypass) {
            // exact disabled: copy unchanged, zero latency (already in place)
            // left/right unchanged
            continue;
        }

        double c = control_.tick();
        double r = std::exp2(c / 1200.0);

        bool wantDual = (std::fabs(c) > 1e-9);
        if (wantDual) {
            if (crossfadeAlpha_ < 1.0)
                crossfadeAlpha_ = std::min(1.0, crossfadeAlpha_ + inc);
        } else {
            if (crossfadeAlpha_ > 0.0)
                crossfadeAlpha_ = std::max(0.0, crossfadeAlpha_ - inc);
        }

        // Fixed delay output.
        float fixedL = readTap(bufL_, writePos_, capacity_, static_cast<double>(nominalLatency_));
        float fixedR = readTap(bufR_, writePos_, capacity_, static_cast<double>(nominalLatency_));

        // Dual-tap output.
        double dA = dMin_ + sweepW_ * phi_;
        double fracPhi = phi_ + 0.5;
        fracPhi -= std::floor(fracPhi);
        double dB = dMin_ + sweepW_ * fracPhi;
        float tapA_L = readTap(bufL_, writePos_, capacity_, dA);
        float tapA_R = readTap(bufR_, writePos_, capacity_, dA);
        float tapB_L = readTap(bufL_, writePos_, capacity_, dB);
        float tapB_R = readTap(bufR_, writePos_, capacity_, dB);

        double wA = std::sin(kPi * phi_);
        wA = wA * wA;
        double wB = 1.0 - wA;

        float dualL = static_cast<float>(wA * tapA_L + wB * tapB_L);
        float dualR = static_cast<float>(wA * tapA_R + wB * tapB_R);

        float outL = static_cast<float>((1.0 - crossfadeAlpha_) * fixedL + crossfadeAlpha_ * dualL);
        float outR = static_cast<float>((1.0 - crossfadeAlpha_) * fixedR + crossfadeAlpha_ * dualR);

        // Write input to delay buffers.
        bufL_[writePos_] = xL;
        bufR_[writePos_] = xR;
        writePos_ = (writePos_ + 1) % capacity_;

        // Update phi.
        phi_ += (1.0 - r) / sweepW_;
        phi_ -= std::floor(phi_);
        if (phi_ < 0)
            phi_ += 1.0;

        left[i] = outL;
        right[i] = outR;
    }
}

std::int32_t VoiceMasterMicroTuner::latencySamples() const noexcept {
    if (cfg_.followAmount01 == 0.0f)
        return 0;
    return nominalLatency_;
}

float VoiceMasterMicroTuner::currentShiftCents() const noexcept {
    return static_cast<float>(control_.commandCents());
}

float VoiceMasterMicroTuner::estimatedCenterCents() const noexcept {
    return static_cast<float>(control_.filteredResidual());
}

} // namespace dsp::m5
