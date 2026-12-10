#include "TimbralMirrorReference.h"

#include <gtest/gtest.h>

#include <bit>
#include <cstring>
#include <numeric>
#include <span>
#include <string_view>
#include <vector>

namespace dsp::m5 {
struct TimbralMirrorTestAccess {
    static auto histories(const TimbralMirror &mirror) {
        std::array<double, 32> values{};
        auto next = values.begin();
        for (const auto &band : mirror.bands_) {
            for (const auto *channel : {&band.left, &band.right}) {
                *next++ = channel->x1;
                *next++ = channel->x2;
                *next++ = channel->delta1;
                *next++ = channel->delta2;
            }
        }
        return values;
    }
};
} // namespace dsp::m5

namespace {
using namespace dsp::m5;
using namespace timbral_reference;

constexpr BandGains kIndependent{
    .lowShelfDb = 3, .lowerMidDb = -3.5, .articulationDb = 2, .airDb = 2.5};
constexpr std::array kFrequencies{30.0,   60.0,   100.0,  150.0,  320.0,   700.0,
                                  1200.0, 2200.0, 4000.0, 7500.0, 10000.0, 16000.0};
enum class Entry { Direct, Planar, External, Features, Interleaved, InterleavedExternal };
constexpr std::array kEntries{Entry::Direct,   Entry::Planar,      Entry::External,
                              Entry::Features, Entry::Interleaved, Entry::InterleavedExternal};

void render(TimbralMirror &mirror, Entry entry, std::span<float> left, std::span<float> right,
            const TimbralMirrorControl &control = TimbralMirrorControl{},
            const TimbralFeatures &features = {}) {
    switch (entry) {
    case Entry::Direct:
        mirror.process(left.data(), right.data(), left.size());
        return;
    case Entry::Planar: {
        float *channels[] = {left.data(), right.data()};
        mirror.process(channels, 2, left.size());
        return;
    }
    case Entry::External:
        mirror.process(left.data(), right.data(), left.size(), control);
        return;
    case Entry::Features:
        mirror.process(left.data(), right.data(), left.size(), features);
        return;
    case Entry::Interleaved:
    case Entry::InterleavedExternal: {
        std::array<float, 8192> stereo;
        for (std::size_t i = 0; i < left.size(); ++i) {
            stereo[2 * i] = left[i];
            stereo[2 * i + 1] = right[i];
        }
        if (entry == Entry::Interleaved)
            mirror.processStereoInPlace(stereo.data(), left.size());
        else
            mirror.processStereoInPlace(stereo.data(), left.size(), control);
        for (std::size_t i = 0; i < left.size(); ++i) {
            left[i] = stereo[2 * i];
            right[i] = stereo[2 * i + 1];
        }
        return;
    }
    }
}

BandGains featureGains(double balance, double activity, const TimbralMirrorConfig &cfg = {}) {
    const double falsetto = 3 * balance * balance - 2 * balance * balance * balance;
    const double mix = cfg.strength01 * activity;
    return {.lowShelfDb = mix * falsetto * cfg.lowShelfMaxDb,
            .lowerMidDb = -mix * (1 - falsetto) * cfg.lowerMidMaxCutDb,
            .articulationDb = mix * (1 - falsetto) * cfg.articulationMaxDb,
            .airDb = mix * falsetto * cfg.airMaxDb};
}

template <typename T> bool bitsEqual(std::span<const T> a, std::span<const T> b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size_bytes()) == 0;
}

struct ResponseError {
    double db = 0;
    double hz = 0;
};

ResponseError checkImpulse(TimbralMirror &mirror, BandGains expected, Entry entry = Entry::Direct,
                           const TimbralMirrorControl &control = TimbralMirrorControl{},
                           const TimbralFeatures &features = {}) {
    std::array<float, 4096> left{}, right{};
    for (int i = 0; i < 12; ++i) {
        left.fill(0);
        right.fill(0);
        render(mirror, entry, left, right, control, features);
    }
    left.fill(0);
    right.fill(0);
    left.front() = right.front() = 1;
    render(mirror, entry, left, right, control, features);
    EXPECT_EQ(mirror.latencySamples(), 0u);
    double b0 = 1;
    for (const auto &band : kDesigns)
        b0 *= band.atGain(expected[band.band]).b0;
    EXPECT_NEAR(left.front(), b0, 2e-6);
    EXPECT_TRUE(bitsEqual<float>(left, right));
    ResponseError worst;
    for (const double hz : kFrequencies) {
        std::complex<double> fft = 0;
        for (std::size_t i = 0; i < left.size(); ++i)
            fft += static_cast<double>(left[i]) * std::polar(1.0, -kTau * hz / kRate * i);
        const double error = std::abs(db(std::abs(fft)) - db(std::abs(response(expected, hz))));
        EXPECT_LE(error, 0.5) << "frequency " << hz;
        if (error > worst.db)
            worst = {error, hz};
    }
    return worst;
}

TEST(TimbralMirrorTest, IndividualBandsRouteToTheirOwnRbjResponses) {
    for (const auto &band : kDesigns) {
        SCOPED_TRACE(band.hz);
        BandGains gain;
        gain[band.band] = -3.15;
        TimbralMirror mirror;
        // Exercise the legacy adapter as well as the named external request.
        mirror.setGains(gain.lowShelfDb, gain.airDb, gain.lowerMidDb, gain.articulationDb);
        checkImpulse(mirror, gain);
        EXPECT_EQ(mirror.currentGains(), gain);
        TimbralMirrorControl control;
        control.setTargets(gain);
        TimbralMirror external;
        checkImpulse(external, gain, Entry::External, control);
    }
}

TEST(TimbralMirrorTest, StaticCascadeAtChestFalsettoIntermediateAndIndependentGains) {
    ResponseError worst;
    for (double balance : {0.0, 0.25, 0.5, 0.75, 1.0}) {
        SCOPED_TRACE(balance);
        TimbralMirror mirror;
        const auto error =
            checkImpulse(mirror, featureGains(balance, 1), Entry::Features, TimbralMirrorControl{},
                         {.balance = balance, .activity = 1});
        if (error.db > worst.db)
            worst = error;
    }
    TimbralMirror mirror;
    mirror.setGains(kIndependent);
    const auto error = checkImpulse(mirror, kIndependent);
    if (error.db > worst.db)
        worst = error;
    RecordProperty("worst_response_db", worst.db);
    RecordProperty("worst_response_hz", worst.hz);
}

TEST(TimbralMirrorTest, CoefficientGridInterpolatesContinuouslyAndKeepsSchurMargins) {
    TimbralMirror mirror;
    double worstError = 0, maxRadius = 0, worstHz = 0, worstGain = 0;
    for (const auto &band : kDesigns) {
        const auto zero = mirror.coeffsAt(band.band, 0);
        EXPECT_EQ(zero.b0, 1);
        EXPECT_EQ(zero.b1, zero.a1);
        EXPECT_EQ(zero.b2, zero.a2);
        for (const auto sign : {-1.0, 1.0}) {
            const auto next = mirror.coeffsAt(band.band, sign * 1e-6);
            EXPECT_NEAR(next.a1, zero.a1, 1e-6);
            EXPECT_NEAR(next.a2, zero.a2, 1e-6);
        }
        for (int step = 0; step <= 1600; ++step) {
            const double gain = (step - 800) * 0.005;
            const auto c = mirror.coeffsAt(band.band, gain);
            ASSERT_GT(1 + c.a1 + c.a2, 0) << band.hz << ' ' << gain;
            ASSERT_GT(1 - c.a1 + c.a2, 0) << band.hz << ' ' << gain;
            ASSERT_GT(1 - c.a2, 0) << band.hz << ' ' << gain;
            const auto root = std::sqrt(std::complex<double>(c.a1 * c.a1 - 4 * c.a2));
            maxRadius = std::max(
                {maxRadius, std::abs((-c.a1 + root) / 2.0), std::abs((-c.a1 - root) / 2.0)});
            const Biquad interpolated{c.b0, c.b1, c.b2, c.a1, c.a2};
            const auto exact = band.atGain(gain);
            for (double hz : kFrequencies) {
                const double error = std::abs(db(std::abs(interpolated.at(hz) / exact.at(hz))));
                if (error > worstError) {
                    worstError = error;
                    worstHz = hz;
                    worstGain = gain;
                }
            }
        }
    }
    EXPECT_LE(worstError, 0.05) << worstHz << " Hz, gain " << worstGain;
    EXPECT_LT(maxRadius, 1.0);
    RecordProperty("max_interpolation_db", worstError);
    RecordProperty("max_interpolation_hz", worstHz);
    RecordProperty("max_pole_radius", maxRadius);
}

TEST(TimbralMirrorTest, AllEntryPointsHonorStrengthAndInitialEnable) {
    for (const auto entry : kEntries) {
        for (double strength : {0.0, 0.5, 1.0}) {
            SCOPED_TRACE(static_cast<int>(entry));
            SCOPED_TRACE(strength);
            for (bool enabled : {false, true}) {
                TimbralMirrorConfig cfg;
                cfg.enabled = enabled;
                cfg.strength01 = strength;
                TimbralMirror mirror(cfg);
                constexpr TimbralFeatures f{.balance = 0.5, .activity = 1};
                const auto raw = featureGains(f.balance, f.activity);
                TimbralMirrorControl control;
                control.setTargets(raw);
                control.process(7); // Never consumed as a smoothed request.
                mirror.setGains(raw);
                const auto expected = featureGains(f.balance, f.activity, cfg);
                if (enabled && strength != 0) {
                    checkImpulse(mirror, expected, entry, control, f);
                } else {
                    const std::array<float, 4> input{-0.0f, -0.5f, 0.3f, 1.0f};
                    auto left = input, right = input;
                    render(mirror, entry, left, right, control, f);
                    EXPECT_TRUE(bitsEqual<float>(left, input));
                    EXPECT_TRUE(bitsEqual<float>(right, input));
                }
            }
        }
    }
}

TEST(TimbralMirrorTest, FeaturesUseCustomLimitsAndDropoutsSettleToExactNeutral) {
    const TimbralMirrorConfig cfg{.airMaxDb = 1,
                                  .lowerMidMaxCutDb = 2,
                                  .articulationMaxDb = 0.25,
                                  .lowShelfMaxDb = 3.8,
                                  .strength01 = 0.5};
    for (const auto &dropout :
         {TimbralFeatures{}, TimbralFeatures{.balance = 1, .activity = 1, .enabled = false},
          TimbralFeatures{.balance = std::numeric_limits<double>::quiet_NaN(), .activity = 1},
          TimbralFeatures{.balance = 0, .activity = std::numeric_limits<double>::infinity()}}) {
        TimbralMirror mirror(cfg);
        const TimbralFeatures active{.balance = 0.25, .activity = 1};
        checkImpulse(mirror, featureGains(active.balance, active.activity, cfg), Entry::Features,
                     TimbralMirrorControl{}, active);
        std::array<float, 4096> input, left, right;
        for (std::size_t n = 0; n < input.size(); ++n)
            input[n] = static_cast<float>(std::sin(kTau * 103 * n / kRate));
        input.back() = -0.0f;
        for (int i = 0; i < 12; ++i) {
            left = right = input;
            mirror.process(left.data(), right.data(), left.size(), dropout);
        }
        EXPECT_EQ(mirror.currentGains(), BandGains{});
        EXPECT_EQ(mirror.requestedTargets(), BandGains{});
        EXPECT_TRUE(bitsEqual<float>(left, input));
        EXPECT_TRUE(bitsEqual<float>(right, input));
    }
}

TEST(TimbralMirrorTest, T95ForEveryEntryPointUsesPreparedSampleRateAndConfiguredTime) {
    for (const auto entry : kEntries) {
        for (double ms : {15.0, 30.0}) {
            SCOPED_TRACE(static_cast<int>(entry));
            SCOPED_TRACE(ms);
            TimbralMirror mirror(TimbralMirrorConfig{.smoothingMs = ms});
            mirror.prepare(96000, 1024);
            TimbralMirrorControl control;
            control.setControl(1, 1);
            mirror.setGains(control.requestedTargets());
            std::vector<float> left(static_cast<int>(96 * ms)), right(left.size());
            constexpr TimbralFeatures active{.balance = 1, .activity = 1};
            render(mirror, entry, std::span(left).first(left.size() - 1),
                   std::span(right).first(right.size() - 1), control, active);
            EXPECT_LT(mirror.currentLowShelfDb(), 2.85);
            render(mirror, entry, std::span(left).last(1), std::span(right).last(1), control,
                   active);
            EXPECT_NEAR(mirror.currentLowShelfDb(), 2.85, 1e-12);

            control.setTargets(BandGains{});
            mirror.setGains(BandGains{});
            render(mirror, entry, left, right, control, TimbralFeatures{});
            EXPECT_NEAR(mirror.currentLowShelfDb(), 0.1425, 1e-12);
        }
    }
}

TEST(TimbralMirrorTest, CustomBandDesignAndLegacyAliasesReachPreparedTables) {
    const TimbralMirrorConfig cfg{.deepLowHz = 80,
                                  .deepLowMaxDb = 2,
                                  .airHz = 7100,
                                  .lowerMidHz = 350,
                                  .lowerMidQ = 1.2,
                                  .articulationHz = 2300,
                                  .articulationQ = 1.5,
                                  .lowShelfFreqHz = 125,
                                  .lowerMidFreqHz = 427,
                                  .bypassCrossfadeMs = 25};
    TimbralMirror mirror(cfg);
    mirror.prepare(512);
    for (const auto &design :
         {Design(BandId::LowShelf, 125), Design(BandId::LowerMid, 427, 1.2),
          Design(BandId::Articulation, 2300, 1.5), Design(BandId::Air, 7100)}) {
        const auto coefficient = mirror.coeffsAt(design.band, -3.2);
        const Biquad actual{coefficient.b0, coefficient.b1, coefficient.b2, coefficient.a1,
                            coefficient.a2};
        EXPECT_NEAR(db(std::abs(actual.at(design.hz))),
                    db(std::abs(design.atGain(-3.2).at(design.hz))), 1e-9)
            << design.hz;
    }
    std::array<float, 1200> left{}, right{};
    mirror.process(left.data(), right.data(), left.size(),
                   TimbralFeatures{.balance = 1, .activity = 1});
    EXPECT_EQ(mirror.requestedTargets().lowShelfDb, 2);
    mirror.setEnabled(false);
    mirror.process(left.data(), right.data(), left.size() - 1);
    EXPECT_GT(mirror.wetMix(), 0);
    mirror.process(left.data(), right.data(), 1);
    EXPECT_EQ(mirror.wetMix(), 0);
}

TEST(TimbralMirrorTest, FirstEnableReenableAndUpdatesWhileBypassedRestoreExpectedCascade) {
    TimbralMirror mirror(TimbralMirrorConfig{.enabled = false});
    mirror.setGains(kIndependent);
    std::array<float, 4096> input, left, right;
    input.fill(0.75f);
    input[0] = -0.0f;
    left = right = input;
    mirror.process(left.data(), right.data(), left.size());
    ASSERT_TRUE(bitsEqual<float>(left, input));
    ASSERT_TRUE(bitsEqual<float>(right, input));
    EXPECT_EQ(mirror.requestedTargets(), kIndependent);
    mirror.setEnabled(true);
    const auto first = checkImpulse(mirror, kIndependent);

    mirror.setEnabled(false);
    left = right = input;
    mirror.process(left.data(), right.data(), left.size());
    EXPECT_TRUE(bitsEqual<float>(std::span(left).subspan(959), std::span(input).subspan(959)));
    EXPECT_TRUE(bitsEqual<float>(std::span(right).subspan(959), std::span(input).subspan(959)));
    EXPECT_EQ(mirror.requestedTargets(), kIndependent);
    mirror.setEnabled(true);
    const auto restored = checkImpulse(mirror, kIndependent);

    mirror.setEnabled(false);
    constexpr BandGains next{-2, 3, -1, -0.625};
    mirror.setGains(next);
    left = right = input;
    mirror.process(left.data(), right.data(), left.size());
    EXPECT_EQ(mirror.requestedTargets(), next);
    mirror.setEnabled(true);
    const auto latest = checkImpulse(mirror, next);
    RecordProperty("first_enable_error_db", first.db);
    RecordProperty("reenable_error_db", restored.db);
    RecordProperty("bypassed_update_error_db", latest.db);
}

TEST(TimbralMirrorTest, WetDryRampEndsAt960SamplesAndReversesWithoutRestarting) {
    TimbralMirror mirror;
    constexpr float dry = 0.25f;
    mirror.setGains({.lowShelfDb = 4});
    std::array<float, 4096> left, right;
    for (int block = 0; block < 8; ++block) {
        left.fill(dry);
        right = left;
        mirror.process(left.data(), right.data(), left.size());
    }
    const double wet = dry * std::pow(10.0, 4.0 / 20);
    ASSERT_NEAR(left.back(), wet, 1e-7);
    mirror.setEnabled(false);
    const auto check = [&](int position) {
        float l = dry;
        float r = dry;
        mirror.process(&l, &r, 1);
        const double t = position / 960.0;
        const double mix = 3 * t * t - 2 * t * t * t;
        EXPECT_NEAR(mirror.wetMix(), mix, 1e-15); // independent polynomial evaluation, rounded
        EXPECT_NEAR(l, dry + (wet - dry) * mix, 3e-8) << position;
        EXPECT_EQ(l, r);
        if (position == 0) {
            EXPECT_EQ(l, dry);
        }
    };
    for (int position = 959; position >= 0; --position)
        check(position);
    EXPECT_EQ(mirror.currentLowShelfDb(), 4);
    mirror.setEnabled(true);
    for (int position = 1; position <= 960; ++position)
        check(position);
    for (int toggle = 0; toggle < 12; ++toggle) {
        mirror.setEnabled(false);
        for (int position = 959; position >= 937; --position)
            check(position);
        mirror.setEnabled(true);
        for (int position = 938; position <= 960; ++position)
            check(position);
    }
    RecordProperty("bypass_ramp_frames", 960);
    RecordProperty("bypass_ramp_ms", 20);
}

TEST(TimbralMirrorTest, RevisionInvalidationAndResetDoNotUnmaskStaleShadowState) {
    const std::array<float, 8> input{-0.0f, 0.5f, -0.3f, 1, -0.8f, -1, 0, 0.25f};
    for (bool reset : {false, true}) {
        TimbralMirror mirror(TimbralMirrorConfig{.enabled = false});
        TimbralMirrorControl old;
        old.setTargets(kIndependent);
        std::array<float, 4096> left, right;
        left.fill(0.25f);
        right = left;
        mirror.process(left.data(), right.data(), left.size(), old);
        ASSERT_TRUE(mirror.hasRequest());
        ASSERT_GT(mirror.currentLowShelfDb(), 2.9);
        mirror.setEnabled(true);
        checkImpulse(mirror, kIndependent);
        mirror.setEnabled(false);
        mirror.process(left.data(), right.data(), left.size());
        ASSERT_EQ(mirror.wetMix(), 0);
        if (reset)
            mirror.reset();
        else
            mirror.setRevision(11);
        mirror.setEnabled(true);
        auto l = input, r = input;
        mirror.process(l.data(), r.data(), l.size());
        EXPECT_TRUE(bitsEqual<float>(l, input));
        EXPECT_TRUE(bitsEqual<float>(r, input));
        EXPECT_FALSE(mirror.hasRequest());
        EXPECT_EQ(mirror.requestedTargets(), BandGains{});
        if (!reset) {
            EXPECT_EQ(mirror.wetMix(), 0);
            l = r = input;
            mirror.process(l.data(), r.data(), l.size(), old);
            EXPECT_FALSE(mirror.hasRequest());
            EXPECT_TRUE(bitsEqual<float>(l, input));
            mirror.process(l.data(), r.data(), l.size(),
                           TimbralFeatures{.balance = 1, .activity = 1});
            EXPECT_FALSE(mirror.hasRequest());
            EXPECT_TRUE(bitsEqual<float>(l, input));
            old.setRevision(11);
            old.setTargets(kIndependent);
        }
        checkImpulse(mirror, kIndependent, Entry::External, old);
    }
}

TEST(TimbralMirrorTest, StrengthZeroSettlesWhileEnabledOrBypassedAndResetReplaysFreshState) {
    for (bool enabled : {true, false}) {
        TimbralMirror mirror;
        mirror.setGains(kIndependent);
        checkImpulse(mirror, kIndependent);
        mirror.setConfig({.enabled = enabled, .strength01 = 0});
        std::array<float, 4096> dry{}, left, right;
        for (std::size_t n = 0; n < dry.size(); ++n)
            dry[n] = static_cast<float>(std::sin(kTau * 70 * n / kRate));
        dry[4093] = -0.0f;
        for (int i = 0; i < 12; ++i) {
            left = right = dry;
            mirror.process(left.data(), right.data(), left.size());
        }
        EXPECT_TRUE(bitsEqual<float>(left, dry));
        EXPECT_TRUE(bitsEqual<float>(right, dry));
        EXPECT_EQ(mirror.currentGains(), BandGains{});
        mirror.setEnabled(true);
        left = right = dry;
        mirror.process(left.data(), right.data(), left.size());
        EXPECT_TRUE(bitsEqual<float>(left, dry));
        EXPECT_TRUE(bitsEqual<float>(right, dry));

        mirror.setConfig({});
        mirror.reset();
        ASSERT_FALSE(mirror.hasRequest());
        EXPECT_EQ(TimbralMirrorTestAccess::histories(mirror), (std::array<double, 32>{}));
        TimbralMirror fresh;
        fresh.setGains(kIndependent);
        mirror.setGains(kIndependent);
        left = right = dry;
        auto freshLeft = left, freshRight = right;
        mirror.process(left.data(), right.data(), left.size());
        fresh.process(freshLeft.data(), freshRight.data(), freshLeft.size());
        EXPECT_TRUE(bitsEqual<float>(left, freshLeft));
        EXPECT_TRUE(bitsEqual<float>(right, freshRight));
        EXPECT_EQ(mirror.currentGains(), fresh.currentGains());
        EXPECT_EQ(mirror.wetMix(), fresh.wetMix());
    }
}

TEST(TimbralMirrorTest, StereoPolarityAndAnUnexcitedChannelArePreserved) {
    for (bool opposite : {false, true}) {
        TimbralMirror mirror;
        mirror.setGains(kIndependent);
        std::array<float, 4096> l, r;
        for (std::size_t i = 0; i < l.size(); ++i) {
            l[i] = static_cast<float>(0.5 * std::cos(kTau * 320 * i / kRate));
            r[i] = opposite ? -l[i] : 0.0f;
        }
        mirror.process(l.data(), r.data(), l.size());
        for (std::size_t i = 0; i < l.size(); ++i)
            ASSERT_EQ(r[i], opposite ? -l[i] : 0.0f) << i;
    }
}

struct PartitionResult {
    std::vector<float> left, right;
    BandGains requested, smoothed;
    double wetMix{};
    bool valid{};
    std::array<double, 32> histories{};
};

auto gainBits(BandGains gains) {
    return std::array{std::bit_cast<std::uint64_t>(gains.lowShelfDb),
                      std::bit_cast<std::uint64_t>(gains.lowerMidDb),
                      std::bit_cast<std::uint64_t>(gains.articulationDb),
                      std::bit_cast<std::uint64_t>(gains.airDb)};
}

PartitionResult partitioned(Entry entry, std::span<const std::size_t> sizes) {
    constexpr std::array<std::size_t, 7> events{0, 6003, 7079, 13337, 13477, 20009, 26121};
    PartitionResult result;
    result.left.resize(events.back());
    result.right.resize(events.back());
    for (std::size_t n = 0; n < events.back(); ++n) {
        result.left[n] = static_cast<float>(0.6 * std::sin(kTau * 180 * n / kRate));
        result.right[n] = static_cast<float>(0.4 * std::cos(kTau * 2107 * n / kRate));
    }
    TimbralMirror mirror;
    TimbralMirrorControl control;
    for (std::size_t e = 0, block = 0; e + 1 < events.size(); ++e) {
        const TimbralFeatures features{.balance = 0.25 * (e % 5), .activity = e == 3 ? 0.0 : 1.0};
        const auto gains = featureGains(features.balance, features.activity);
        control.setTargets(gains);
        control.process(17 + e);
        mirror.setGains(gains);
        mirror.setEnabled(e != 1 && e != 3);
        for (std::size_t done = events[e]; done < events[e + 1];) {
            const auto frames = std::min(sizes[block++ % sizes.size()], events[e + 1] - done);
            render(mirror, entry, std::span(result.left).subspan(done, frames),
                   std::span(result.right).subspan(done, frames), control, features);
            done += frames;
        }
    }
    result.requested = mirror.requestedTargets();
    result.smoothed = mirror.currentGains();
    result.wetMix = mirror.wetMix();
    result.valid = mirror.hasRequest();
    result.histories = TimbralMirrorTestAccess::histories(mirror);
    return result;
}

TEST(TimbralMirrorTest, AllPartitionsAndEntryPointsPreservePcmAndFinalStateBitwise) {
    constexpr std::array<std::size_t, 1> one{1};
    constexpr std::array<std::size_t, 6> irregular{7, 3999, 111, 512, 3, 61};
    const auto expected = partitioned(Entry::Direct, one);
    ASSERT_EQ(expected.smoothed, (BandGains{.lowerMidDb = -3.5, .articulationDb = 2}));
    ASSERT_EQ(expected.wetMix, 1);
    ASSERT_TRUE(expected.valid);
    for (const auto entry : kEntries) {
        SCOPED_TRACE(static_cast<int>(entry));
        const auto check = [&](const auto &sizes) {
            SCOPED_TRACE(sizes.front());
            const auto got = partitioned(entry, sizes);
            EXPECT_TRUE(bitsEqual<float>(got.left, expected.left));
            EXPECT_TRUE(bitsEqual<float>(got.right, expected.right));
            EXPECT_EQ(gainBits(got.requested), gainBits(expected.requested));
            EXPECT_EQ(gainBits(got.smoothed), gainBits(expected.smoothed));
            EXPECT_EQ(std::bit_cast<std::uint64_t>(got.wetMix),
                      std::bit_cast<std::uint64_t>(expected.wetMix));
            EXPECT_EQ(got.valid, expected.valid);
            EXPECT_TRUE(bitsEqual<double>(got.histories, expected.histories));
        };
        for (std::size_t block : {1, 64, 128, 256, 511, 512, 1024, 4096})
            check(std::array{block});
        check(irregular);
    }
}

struct TransitionCase {
    const char *name;
    bool changeGains;
    bool toggleBypass;
    Entry entry;
    bool toggleSource = false;
};

class TimbralMirrorTransitionTest : public testing::TestWithParam<TransitionCase> {};

TEST_P(TimbralMirrorTransitionTest, OriginalSixtySecondAuditDetector) {
    const auto [name, change, toggle, entry, toggleSource] = GetParam();
    SCOPED_TRACE(name);
    constexpr std::size_t total = 2880000;
    constexpr std::size_t blockSize = 512;
    AuditSchedule schedule;
    AuditDetector detector;
    TimbralMirror mirror;
    TimbralMirrorControl control;
    TimbralFeatures features;
    std::array<float, blockSize> left, right;
    double outputPeak = 0;
    for (std::size_t n = 0; n < total; n += blockSize) {
        const auto frames = std::min(blockSize, total - n);
        if (change && n % 1024 == 0) {
            schedule.update();
            mirror.setGains(schedule.gains);
            control.setControl(schedule.balance, 1);
            features.balance = schedule.balance;
            features.activity = 1;
        }
        if (toggle && n % 51200 == 0) {
            const bool enabled = (n / 51200) % 2 == 0;
            if (toggleSource) {
                control.setEnabled(enabled);
                features.enabled = enabled;
            } else {
                mirror.setEnabled(enabled);
            }
        }
        for (std::size_t i = 0; i < frames; ++i)
            left[i] = right[i] = static_cast<float>(0.5 * std::sin((kTau * 180 / kRate) * (n + i)));
        render(mirror, entry, std::span(left).first(frames), std::span(right).first(frames),
               control, features);
        for (std::size_t i = 0; i < frames; ++i) {
            detector.push(left[i], n + i);
            outputPeak = std::max(outputPeak, std::abs(double(left[i])));
        }
    }
    EXPECT_LE(detector.peak, 0.001);
    EXPECT_GT(outputPeak, 0.49);
    if (!change) {
        EXPECT_NEAR(detector.peak, 0.000032, 5e-7);
    }
    RecordProperty("detector_peak", detector.peak);
    RecordProperty("detector_dbfs", db(detector.peak));
    RecordProperty("output_peak", outputPeak);
}

INSTANTIATE_TEST_SUITE_P(
    Audit, TimbralMirrorTransitionTest,
    testing::Values(TransitionCase{"NoChanges", false, false, Entry::Direct},
                    TransitionCase{"BypassOnly", false, true, Entry::Direct},
                    TransitionCase{"SetGains", true, false, Entry::Direct},
                    TransitionCase{"SetGainsAndBypass", true, true, Entry::Direct},
                    TransitionCase{"External", true, false, Entry::External},
                    TransitionCase{"ExternalSourceToggle", true, true, Entry::External, true},
                    TransitionCase{"ExternalAndMirrorBypass", true, true, Entry::External},
                    TransitionCase{"Features", true, false, Entry::Features},
                    TransitionCase{"FeaturesSourceToggle", true, true, Entry::Features, true},
                    TransitionCase{"FeaturesAndMirrorBypass", true, true, Entry::Features}),
    [](const testing::TestParamInfo<TransitionCase> &p) { return p.param.name; });

TEST(TimbralMirrorTest, ExactRbjDfiReferencePassesOriginalAuditSchedule) {
    constexpr std::size_t total = 2880000;
    const double alpha = std::pow(0.05, 1.0 / 720);
    AuditSchedule schedule;
    AuditDetector detector;
    std::array<History, 4> state{};
    BandGains gains;
    for (std::size_t n = 0; n < total; ++n) {
        if (n % 1024 == 0)
            schedule.update();
        double x = static_cast<float>(0.5 * std::sin((kTau * 180 / kRate) * n));
        for (std::size_t i = 0; i < kDesigns.size(); ++i) {
            const auto &design = kDesigns[i];
            auto &gain = gains[design.band];
            gain = alpha * gain + (1 - alpha) * schedule.gains[design.band];
            x = state[i].tick(x, design.atGain(gain));
        }
        detector.push(static_cast<float>(x), n);
    }
    EXPECT_GT(detector.peak, 0.00005);
    EXPECT_LE(detector.peak, 0.001);
    RecordProperty("exact_rbj_peak", detector.peak);
    RecordProperty("exact_rbj_dbfs", db(detector.peak));
}

enum class Signal { Constant, LowSine, HighSine, Multitone, Noise, Impulse };
struct StabilityCase {
    const char *name;
    Signal signal;
};

class TimbralMirrorStabilityTest : public testing::TestWithParam<StabilityCase> {};

TEST_P(TimbralMirrorStabilityTest, FullScaleVaryingCascadeRemainsBoundedAndDecays) {
    constexpr std::size_t energized = 24000, tail = 24000;
    TimbralMirror mirror;
    const double alpha = std::pow(0.05, 1.0 / 720);
    const auto signal = GetParam().signal;
    double outputPeak = 0, statePeak = 0, endState = 0, errorPeak = 0, tailPeak = 0;
    int mixPosition = 960;
    bool enabled = true;
    std::uint32_t noise = 0xC0AB13;
    AuditSchedule schedule;
    std::array<History, 4> reference{};
    BandGains target, smoothed;
    for (std::size_t n = 0; n < energized + tail; ++n) {
        if (n % 137 == 0) {
            schedule.update();
            target = schedule.gains;
            mirror.setGains(target);
        }
        if (n % 103 == 0) {
            enabled = !enabled;
            mirror.setEnabled(enabled);
        }
        float input = 0;
        if (n < energized) {
            switch (signal) {
            case Signal::Constant:
                input = 1.0f;
                break;
            case Signal::LowSine:
                input = static_cast<float>(std::cos(kTau * 31 * n / kRate));
                break;
            case Signal::HighSine:
                input = static_cast<float>(std::cos(kTau * 15077 * n / kRate));
                break;
            case Signal::Multitone:
                input = static_cast<float>((std::cos(kTau * 87 * n / kRate) +
                                            std::cos(kTau * 1013 * n / kRate) +
                                            std::cos(kTau * 10653 * n / kRate)) /
                                           3);
                break;
            case Signal::Noise:
                noise = noise * 1664525u + 1013904223u;
                input = static_cast<float>(2 * (noise / 4294967295.0) - 1);
                break;
            case Signal::Impulse:
                input = n == 0 ? 1.0f : 0.0f;
                break;
            }
        }
        if (signal == Signal::Impulse && n == 0) {
            // Ensure the impulse enters an audible cascade.
            enabled = true;
            mirror.setEnabled(true);
        }
        float left = input;
        float right = -input;
        mirror.process(&left, &right, 1);
        ASSERT_TRUE(std::isfinite(left) && std::isfinite(right)) << n;
        ASSERT_EQ(left, -right) << n;

        double exact = input;
        for (std::size_t i = 0; i < kDesigns.size(); ++i) {
            const auto &design = kDesigns[i];
            auto &gain = smoothed[design.band];
            gain = alpha * gain + (1 - alpha) * target[design.band];
            exact = reference[i].tick(exact, design.atGain(gain));
        }
        mixPosition = std::clamp(mixPosition + (enabled ? 1 : -1), 0, 960);
        const double t = mixPosition / 960.0;
        exact = input + (exact - input) * (3 - 2 * t) * t * t;
        errorPeak = std::max(errorPeak, std::abs(left - exact));
        outputPeak = std::max(outputPeak, std::abs(double(left)));
        double stateAtSample = 0;
        for (double value : TimbralMirrorTestAccess::histories(mirror)) {
            ASSERT_TRUE(std::isfinite(value)) << n;
            stateAtSample = std::max(stateAtSample, std::abs(value));
        }
        statePeak = std::max(statePeak, stateAtSample);
        if (n >= energized + tail / 2) {
            tailPeak = std::max(tailPeak, std::abs(double(left)));
            endState = std::max(endState, stateAtSample);
        }
    }
    EXPECT_LT(statePeak, 8);
    EXPECT_LT(outputPeak, 8);
    EXPECT_GT(outputPeak, 0.5);
    EXPECT_LT(tailPeak, 1e-20);
    EXPECT_LT(endState, 1e-20);
    // The high-frequency fundamental and legitimate EQ modulation are present in
    // the reference, so this is an artifact residual, not a sample-difference gate.
    EXPECT_LE(errorPeak, 0.001);
    RecordProperty("pcm_peak", outputPeak);
    RecordProperty("state_peak", statePeak);
    RecordProperty("reference_residual_peak", errorPeak);
    RecordProperty("last_half_tail_peak", tailPeak);
    RecordProperty("last_half_tail_state", endState);
}

INSTANTIATE_TEST_SUITE_P(Adversarial, TimbralMirrorStabilityTest,
                         testing::Values(StabilityCase{"Constant", Signal::Constant},
                                         StabilityCase{"LowSine", Signal::LowSine},
                                         StabilityCase{"HighSine", Signal::HighSine},
                                         StabilityCase{"Multitone", Signal::Multitone},
                                         StabilityCase{"Noise", Signal::Noise},
                                         StabilityCase{"Impulse", Signal::Impulse}),
                         [](const testing::TestParamInfo<StabilityCase> &p) {
                             return p.param.name;
                         });

TEST(TimbralMirrorTest, RepeatedPositiveAndNegativeZeroCrossingsAndNeutralTail) {
    TimbralMirror mirror;
    AuditDetector detector;
    int toNegative = 0, toPositive = 0;
    constexpr std::size_t length = 144000;
    for (std::size_t n = 0; n < length; ++n) {
        if (n % 1440 == 0) {
            const double gain = (n / 1440) % 2 == 0 ? 4.0 : -4.0;
            mirror.setGains({.lowShelfDb = gain});
        }
        const auto previous = mirror.currentLowShelfDb();
        float left = static_cast<float>(0.5 * std::sin((kTau * 180 / kRate) * n)), right = left;
        mirror.process(&left, &right, 1);
        const auto current = mirror.currentLowShelfDb();
        toPositive += previous < 0 && current >= 0;
        toNegative += previous > 0 && current <= 0;
        detector.push(left, n);
    }
    EXPECT_EQ(toPositive, 49);
    EXPECT_EQ(toNegative, 50);
    EXPECT_LE(detector.peak, 0.001);
    mirror.setGains(BandGains{});
    float dry = -0.0f;
    for (int i = 0; i < 20000; ++i) {
        float left = dry, right = dry;
        mirror.process(&left, &right, 1);
        if (i > 18000) {
            ASSERT_EQ(std::bit_cast<std::uint32_t>(left), std::bit_cast<std::uint32_t>(dry));
            ASSERT_EQ(std::bit_cast<std::uint32_t>(right), std::bit_cast<std::uint32_t>(dry));
        }
    }
    EXPECT_EQ(mirror.currentGains(), BandGains{});
    RecordProperty("zero_crossing_detector_peak", detector.peak);
}
} // namespace
