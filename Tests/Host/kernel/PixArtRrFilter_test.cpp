/**
 * Host unit tests for Hardware::PixArtRrFilter: turning the PixArt HRV
 * algorithm's online R-R reports into RR_INTERVAL values. Pure logic.
 */

#include <cmath>
#include <cstdint>
#include <limits>

#include <gtest/gtest.h>

#include "Hardware/PAH8316LS/PixArtRrFilter.hpp"

namespace {

using Hardware::PixArtRrFilter;

} // namespace

TEST(PixArtRrFilter, MillisecondsPassThrough)
{
    EXPECT_FLOAT_EQ(PixArtRrFilter::toMs(812.5f), 812.5f);
}

TEST(PixArtRrFilter, SecondsAreScaled)
{
    EXPECT_FLOAT_EQ(PixArtRrFilter::toMs(0.8125f), 812.5f);
}

TEST(PixArtRrFilter, OutOfRangeAndNonFiniteAreRejected)
{
    EXPECT_EQ(PixArtRrFilter::toMs(0.0f), 0.0f);
    EXPECT_EQ(PixArtRrFilter::toMs(-700.0f), 0.0f);
    EXPECT_EQ(PixArtRrFilter::toMs(0.2f), 0.0f);     // 200 ms: faster than 240 bpm
    EXPECT_EQ(PixArtRrFilter::toMs(120.0f), 0.0f);   // neither seconds nor a plausible ms value
    EXPECT_EQ(PixArtRrFilter::toMs(3000.0f), 0.0f);  // slower than 24 bpm
    EXPECT_EQ(PixArtRrFilter::toMs(std::numeric_limits<float>::quiet_NaN()), 0.0f);
    EXPECT_EQ(PixArtRrFilter::toMs(std::numeric_limits<float>::infinity()), 0.0f);
}

TEST(PixArtRrFilter, RangeEdgesAreAccepted)
{
    EXPECT_FLOAT_EQ(PixArtRrFilter::toMs(PixArtRrFilter::kMinRrMs), PixArtRrFilter::kMinRrMs);
    EXPECT_FLOAT_EQ(PixArtRrFilter::toMs(PixArtRrFilter::kMaxRrMs), PixArtRrFilter::kMaxRrMs);
}

TEST(PixArtRrFilter, SampleTimesSpreadAcrossTheBatch)
{
    // 20 samples over one second: 50 ms apart
    EXPECT_EQ(PixArtRrFilter::sampleTimeMs(1000, 2000, 0, 20), 1000u);
    EXPECT_EQ(PixArtRrFilter::sampleTimeMs(1000, 2000, 1, 20), 1050u);
    EXPECT_EQ(PixArtRrFilter::sampleTimeMs(1000, 2000, 19, 20), 1950u);
}

TEST(PixArtRrFilter, SampleTimeHandlesDegenerateBatches)
{
    EXPECT_EQ(PixArtRrFilter::sampleTimeMs(1000, 2000, 3, 0), 1000u);
    EXPECT_EQ(PixArtRrFilter::sampleTimeMs(2000, 2000, 3, 20), 2000u);
    EXPECT_EQ(PixArtRrFilter::sampleTimeMs(2000, 1000, 3, 20), 2000u);
}

TEST(PixArtRrFilter, SampleTimeSurvivesClockWrapRange)
{
    const uint32_t start = 0xFFFFF000u;
    EXPECT_EQ(PixArtRrFilter::sampleTimeMs(start, start + 1000, 10, 20), start + 500);
}

TEST(PixArtRrFilter, FirstIntervalStartsASeries)
{
    PixArtRrFilter f;
    PixArtRrFilter::Interval out {};

    ASSERT_TRUE(f.accept(800.0f, 5, out));
    EXPECT_TRUE(out.discontinuity);

    ASSERT_TRUE(f.accept(810.0f, 5, out));
    EXPECT_FALSE(out.discontinuity);
    EXPECT_FLOAT_EQ(out.rrMs, 810.0f);
}

TEST(PixArtRrFilter, RejectedReportBreaksTheSeries)
{
    PixArtRrFilter f;
    PixArtRrFilter::Interval out {};

    ASSERT_TRUE(f.accept(800.0f, 5, out));
    EXPECT_FALSE(f.accept(5000.0f, 5, out));

    ASSERT_TRUE(f.accept(805.0f, 5, out));
    EXPECT_TRUE(out.discontinuity);
}

TEST(PixArtRrFilter, ResetStartsANewSeries)
{
    PixArtRrFilter f;
    PixArtRrFilter::Interval out {};

    ASSERT_TRUE(f.accept(800.0f, 5, out));
    f.reset();
    ASSERT_TRUE(f.accept(800.0f, 5, out));
    EXPECT_TRUE(out.discontinuity);
}

TEST(PixArtRrFilter, LowConfidenceIsSuspect)
{
    PixArtRrFilter f;
    f.setMinConfidence(3);
    PixArtRrFilter::Interval out {};

    ASSERT_TRUE(f.accept(800.0f, 2, out));
    EXPECT_TRUE(out.artifactSuspect);

    ASSERT_TRUE(f.accept(800.0f, 3, out));
    EXPECT_FALSE(out.artifactSuspect);
}

TEST(PixArtRrFilter, ContiguousBatchesKeepTheSeries)
{
    PixArtRrFilter f;
    PixArtRrFilter::Interval out {};

    f.onBatch(0, 1000);
    ASSERT_TRUE(f.accept(800.0f, 5, out));
    f.onBatch(1000, 2000);
    ASSERT_TRUE(f.accept(800.0f, 5, out));
    EXPECT_FALSE(out.discontinuity);
}

TEST(PixArtRrFilter, BatchGapStartsANewSeries)
{
    PixArtRrFilter f;
    PixArtRrFilter::Interval out {};

    f.onBatch(0, 1000);
    ASSERT_TRUE(f.accept(800.0f, 5, out));
    f.onBatch(1000 + PixArtRrFilter::kMaxBatchGapMs + 1, 2600);
    ASSERT_TRUE(f.accept(800.0f, 5, out));
    EXPECT_TRUE(out.discontinuity);
}

TEST(PixArtRrFilter, FirstBatchIsNotAGap)
{
    PixArtRrFilter f;
    PixArtRrFilter::Interval out {};

    ASSERT_TRUE(f.accept(800.0f, 5, out));   // consumes the initial mark
    f.onBatch(50000, 51000);
    ASSERT_TRUE(f.accept(800.0f, 5, out));
    EXPECT_FALSE(out.discontinuity);
}
