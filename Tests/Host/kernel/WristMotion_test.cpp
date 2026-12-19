/**
 * Host unit tests for Hardware::WristMotion: the wrist motion level over one
 * PPG batch from its accelerometer samples. Pure logic.
 */

#include <cmath>
#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

#include "Hardware/PAH8316LS/WristMotion.hpp"

namespace {

using Hardware::WristMotion;

constexpr float kRangeG = 4.0f;
constexpr float kCountsPerG = 32768.0f / kRangeG;

int16_t counts(float g)
{
    return static_cast<int16_t>(std::lround(g * kCountsPerG));
}

/// 50 samples (1 s at 50 Hz) of gravity along an axis, plus a sine on x
std::vector<int16_t> batch(float gx, float gy, float gz, float sineAmpG, float sineHz)
{
    std::vector<int16_t> xyz;
    for (int i = 0; i < 50; ++i) {
        const float s = sineAmpG * std::sin(2.0f * 3.14159265f * sineHz * static_cast<float>(i) / 50.0f);
        xyz.push_back(counts(gx + s));
        xyz.push_back(counts(gy));
        xyz.push_back(counts(gz));
    }
    return xyz;
}

} // namespace

TEST(WristMotion, StillReadsNearZeroWhateverTheOrientation)
{
    for (const auto &g : {std::vector<float>{0, 0, 1}, std::vector<float>{1, 0, 0},
                          std::vector<float>{0.6f, 0.0f, 0.8f}}) {
        const auto xyz = batch(g[0], g[1], g[2], 0.0f, 0.0f);
        EXPECT_LT(WristMotion::levelMg(xyz.data(), 50, kRangeG), 1.0f);
    }
}

TEST(WristMotion, LevelScalesWithAmplitudeAndRate)
{
    // 50 mg peak at 2 Hz: mean change per 20 ms sample ~ 4 * 50 mg * 2 / 50 = 8 mg
    const auto gentle = batch(0, 0, 1, 0.05f, 2.0f);
    const float gentleMg = WristMotion::levelMg(gentle.data(), 50, kRangeG);
    EXPECT_NEAR(gentleMg, 8.0f, 1.5f);

    // 200 mg peak at 3 Hz: ~48 mg
    const auto busy = batch(0, 0, 1, 0.2f, 3.0f);
    const float busyMg = WristMotion::levelMg(busy.data(), 50, kRangeG);
    EXPECT_NEAR(busyMg, 48.0f, 5.0f);
    EXPECT_GT(busyMg, 20.0f);
}

TEST(WristMotion, TooFewSamplesOrNoDataIsStill)
{
    const int16_t one[3] = {100, 200, 300};
    EXPECT_EQ(WristMotion::levelMg(one, 1, kRangeG), 0.0f);
    EXPECT_EQ(WristMotion::levelMg(nullptr, 50, kRangeG), 0.0f);
    EXPECT_EQ(WristMotion::levelMg(one, 1, 0.0f), 0.0f);
}

TEST(WristMotion, Buckets)
{
    EXPECT_EQ(WristMotion::bucket(2.0f), 0);
    EXPECT_EQ(WristMotion::bucket(7.0f), 1);
    EXPECT_EQ(WristMotion::bucket(15.0f), 2);
    EXPECT_EQ(WristMotion::bucket(30.0f), 3);
    EXPECT_EQ(WristMotion::bucket(300.0f), 4);
}
