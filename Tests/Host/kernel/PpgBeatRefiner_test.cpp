/**
 * Host unit tests for Hardware::PpgBeatRefiner: timing a PPG beat between
 * samples at the heart-rate profile's 20 Hz. Pure logic.
 */

#include <cmath>
#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

#include "Hardware/PAH8316LS/PpgBeatRefiner.hpp"

namespace {

using Hardware::PpgBeatRefiner;

constexpr uint32_t kStepMs = 50;   // 20 Hz

/// One pulse: a fast rise and a slow fall, as a PPG pulse has. Its steepest
/// rise is at beatMs.
double pulse(double tMs, double beatMs)
{
    constexpr double kRiseMs = 60.0;
    constexpr double kFallMs = 220.0;
    const double peakMs = beatMs + kRiseMs;   // a Gaussian's steepest point is one width before its peak
    const double d = tMs - peakMs;
    const double width = (d < 0.0) ? kRiseMs : kFallMs;
    return std::exp(-(d * d) / (2.0 * width * width));
}

struct Signal {
    std::vector<double> beatsMs;
    double amplitude = 20000.0;
    int noise = 0;            ///< +/- counts of deterministic noise
    bool inverted = false;    ///< The sensor reads less light as blood comes in

    int32_t at(uint32_t tMs, uint32_t &seed) const
    {
        double v = 0.0;
        for (double b : beatsMs) {
            v += pulse(static_cast<double>(tMs), b);
        }
        v *= amplitude;
        if (inverted) {
            v = -v;
        }
        if (noise > 0) {
            seed = seed * 1103515245u + 12345u;
            v += static_cast<double>(static_cast<int>((seed >> 16) % (2 * noise + 1)) - noise);
        }
        return static_cast<int32_t>(std::lround(v)) + 100000;
    }
};

/// Push samples from fromMs to toMs inclusive, every kStepMs
void feed(PpgBeatRefiner &refiner, const Signal &signal, uint32_t fromMs, uint32_t toMs)
{
    uint32_t seed = 1;
    for (uint32_t t = fromMs; t <= toMs; t += kStepMs) {
        refiner.push(t, signal.at(t, seed));
    }
}

uint32_t nearestSample(double tMs)
{
    return static_cast<uint32_t>(std::lround(tMs / kStepMs)) * kStepMs;
}

double timeOf(const PpgBeatRefiner::Time &t)
{
    return static_cast<double>(t.ms) + t.fractionMs;
}

} // namespace

// The refined time may sit a fixed few ms from the true edge (the pulse's
// shape skews the sampled slope), which cancels in an interval: what matters
// is that the offset barely changes with where the beat falls between samples
TEST(PpgBeatRefiner, PlacesABeatBetweenSamples)
{
    double lowest = 1e9;
    double highest = -1e9;
    for (double beat : {1000.0, 1012.5, 1025.0, 1037.3, 1049.9}) {
        PpgBeatRefiner refiner;
        Signal signal;
        signal.beatsMs = {beat};
        feed(refiner, signal, 0, 2500);

        PpgBeatRefiner::Time t {};
        ASSERT_TRUE(refiner.refine(nearestSample(beat), 250, t)) << beat;
        const double offset = timeOf(t) - beat;
        EXPECT_LT(std::fabs(offset), 15.0) << beat;
        lowest = std::min(lowest, offset);
        highest = std::max(highest, offset);
    }
    EXPECT_LT(highest - lowest, 6.0);   // whole samples spread over 50 ms
}

TEST(PpgBeatRefiner, IntervalsBeatWholeSamples)
{
    Signal signal;
    const std::vector<double> rr = {812.4, 876.9, 790.2, 905.6, 861.1, 833.3, 798.7};
    double b = 1000.0;
    for (double r : rr) {
        signal.beatsMs.push_back(b);
        b += r;
    }
    signal.beatsMs.push_back(b);
    signal.noise = 20;

    PpgBeatRefiner refiner;
    PpgBeatRefiner::Time prev {};
    bool havePrev = false;
    double worstRefined = 0.0;
    double worstRounded = 0.0;
    uint32_t fedTo = 0;
    for (size_t i = 0; i < signal.beatsMs.size(); ++i) {
        const double beat = signal.beatsMs[i];
        const uint32_t until = nearestSample(beat) + 600;
        feed(refiner, signal, fedTo, until);
        fedTo = until + kStepMs;

        PpgBeatRefiner::Time t {};
        ASSERT_TRUE(refiner.refine(nearestSample(beat), 250, t));
        if (havePrev) {
            const double truth = rr[i - 1];
            const double refined = PpgBeatRefiner::intervalMs(prev, t);
            const double rounded = static_cast<double>(nearestSample(beat)) -
                                   static_cast<double>(nearestSample(signal.beatsMs[i - 1]));
            worstRefined = std::max(worstRefined, std::fabs(refined - truth));
            worstRounded = std::max(worstRounded, std::fabs(rounded - truth));
        }
        prev = t;
        havePrev = true;
    }
    EXPECT_LT(worstRefined, 8.0);
    EXPECT_GT(worstRounded, 20.0);   // what whole samples cost on the same beats
}

TEST(PpgBeatRefiner, EitherPolarity)
{
    PpgBeatRefiner refiner;
    Signal signal;
    signal.inverted = true;
    signal.beatsMs = {1000.0, 1830.0, 2650.0, 3480.0};
    feed(refiner, signal, 0, 4200);

    PpgBeatRefiner::Time prev {};
    for (size_t i = 0; i < signal.beatsMs.size(); ++i) {
        PpgBeatRefiner::Time t {};
        ASSERT_TRUE(refiner.refine(nearestSample(signal.beatsMs[i]), 250, t));
        if (i > 0) {
            EXPECT_NEAR(PpgBeatRefiner::intervalMs(prev, t), signal.beatsMs[i] - signal.beatsMs[i - 1], 6.0);
        }
        prev = t;
    }
    EXPECT_LT(refiner.polarityVotes(), 0);
}

TEST(PpgBeatRefiner, SettledPolarityIgnoresAStrayEdge)
{
    PpgBeatRefiner refiner;
    Signal signal;
    signal.beatsMs = {1000.0, 1830.0, 2650.0, 3480.0, 4300.0};
    feed(refiner, signal, 0, 5000);
    PpgBeatRefiner::Time t {};
    for (size_t i = 0; i < 4; ++i) {
        ASSERT_TRUE(refiner.refine(nearestSample(signal.beatsMs[i]), 250, t));
    }
    EXPECT_GE(refiner.polarityVotes(), PpgBeatRefiner::kPolaritySettled);
}

TEST(PpgBeatRefiner, FlatSignalHasNoBeat)
{
    PpgBeatRefiner refiner;
    for (uint32_t t = 0; t <= 2000; t += kStepMs) {
        refiner.push(t, 5000);
    }
    PpgBeatRefiner::Time t {};
    EXPECT_FALSE(refiner.refine(1000, 250, t));
}

TEST(PpgBeatRefiner, LostSamplesAroundTheEdgeAreRefused)
{
    PpgBeatRefiner refiner;
    Signal signal;
    signal.beatsMs = {1000.0};
    uint32_t seed = 1;
    for (uint32_t t = 0; t <= 2000; t += kStepMs) {
        if (t > 900 && t < 1100) {
            continue;   // a lost stretch next to the edge
        }
        refiner.push(t, signal.at(t, seed));
    }
    PpgBeatRefiner::Time t {};
    if (refiner.refine(1000, 250, t)) {
        // Whatever edge it found, its slope must not span the hole
        EXPECT_TRUE(t.ms + 2 * kStepMs <= 900 || t.ms >= 1100 + 2 * kStepMs) << t.ms;
    }
}

TEST(PpgBeatRefiner, CoversOnlyOnceSamplesPassTheWindow)
{
    PpgBeatRefiner refiner;
    Signal signal;
    signal.beatsMs = {1000.0};
    feed(refiner, signal, 0, 1400);
    EXPECT_FALSE(refiner.covers(1000, 250));   // needs 1000 + 250 + 300
    feed(refiner, signal, 1450, 1550);
    EXPECT_TRUE(refiner.covers(1000, 250));
}

TEST(PpgBeatRefiner, KeepsOnlyTheLatestSamples)
{
    PpgBeatRefiner refiner;
    Signal signal;
    signal.beatsMs = {1000.0, 9000.0};
    feed(refiner, signal, 0, 10000);
    EXPECT_EQ(refiner.size(), PpgBeatRefiner::kCapacity);
    PpgBeatRefiner::Time t {};
    EXPECT_FALSE(refiner.refine(1000, 250, t));   // long gone
    ASSERT_TRUE(refiner.refine(9000, 250, t));
    EXPECT_NEAR(timeOf(t), 9000.0, 15.0);
}

TEST(PpgBeatRefiner, IntervalAcrossTheClockWrap)
{
    const PpgBeatRefiner::Time a {0xFFFFFF00u, 12.5f};
    const PpgBeatRefiner::Time b {0x00000200u, -3.25f};
    EXPECT_FLOAT_EQ(PpgBeatRefiner::intervalMs(a, b), 768.0f - 15.75f);
}

TEST(PpgBeatRefiner, ResetForgetsSamplesAndPolarity)
{
    PpgBeatRefiner refiner;
    Signal signal;
    signal.beatsMs = {1000.0, 1830.0, 2650.0};
    feed(refiner, signal, 0, 3200);
    PpgBeatRefiner::Time t {};
    ASSERT_TRUE(refiner.refine(1000, 250, t));
    refiner.reset();
    EXPECT_EQ(refiner.size(), 0u);
    EXPECT_EQ(refiner.polarityVotes(), 0);
    EXPECT_FALSE(refiner.refine(1000, 250, t));
}
