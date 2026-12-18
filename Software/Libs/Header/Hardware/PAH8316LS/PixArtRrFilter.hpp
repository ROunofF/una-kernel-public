/**
 ******************************************************************************
 * @file    PixArtRrFilter.hpp
 * @brief   Turns the PixArt HRV algorithm's online R-R reports into the
 *          values an RR_INTERVAL frame carries.
 ******************************************************************************
 *
 * Pure: no OS, no vendor library, so the host tests cover it.
 *
 * The RR_INTERVAL contract (SDK SensorDataParserRrInterval.hpp) leaves
 * artefact correction to the consumer. This class only drops values that are
 * not an interval at all, marks the first interval of each series, and turns
 * the algorithm's confidence into the ARTIFACT_SUSPECT hint.
 *
 ******************************************************************************
 */

#ifndef PIXART_RR_FILTER_HPP
#define PIXART_RR_FILTER_HPP

#include <cmath>
#include <cstdint>

namespace Hardware {

class PixArtRrFilter
{
public:
    /// Shortest interval passed on: 240 bpm
    static constexpr float kMinRrMs = 250.0f;
    /// Longest interval passed on: 24 bpm
    static constexpr float kMaxRrMs = 2500.0f;
    /// A raw value below this is read as seconds rather than milliseconds
    static constexpr float kSecondsLimit = 10.0f;
    /// A batch that starts later than this after the previous one ended
    /// means samples were lost
    static constexpr uint32_t kMaxBatchGapMs = 500;

    struct Interval {
        float rrMs;
        bool  discontinuity;
        bool  artifactSuspect;
    };

    /**
     * @brief   The algorithm's R-R value in milliseconds.
     * @return  The interval, or 0 if the value is not a usable interval.
     *
     * PixArt does not document the unit. A value under kSecondsLimit can only
     * be seconds, so it is scaled; anything else is taken as milliseconds.
     */
    static float toMs(float raw)
    {
        if (!std::isfinite(raw) || raw <= 0.0f) {
            return 0.0f;
        }
        const float ms = (raw < kSecondsLimit) ? raw * 1000.0f : raw;
        return (ms >= kMinRrMs && ms <= kMaxRrMs) ? ms : 0.0f;
    }

    /**
     * @brief   Time of one sample inside a batch.
     * @param   startMs  Time of the batch's first sample
     * @param   endMs    Time just after the batch's last sample
     * @param   index    Sample index, 0 based
     * @param   count    Samples in the batch
     */
    static uint32_t sampleTimeMs(uint32_t startMs, uint32_t endMs, uint32_t index, uint32_t count)
    {
        if (count == 0 || endMs <= startMs) {
            return startMs;
        }
        const uint64_t span = endMs - startMs;
        return startMs + static_cast<uint32_t>(span * index / count);
    }

    /// Intervals below this confidence are marked ARTIFACT_SUSPECT
    void setMinConfidence(int value) { mMinConfidence = value; }
    int minConfidence() const { return mMinConfidence; }

    /// Start a new series: the next interval carries DISCONTINUITY
    void reset()
    {
        mPendingDiscontinuity = true;
        mHavePrevBatch = false;
    }

    /// Note a batch, so a gap in the sample stream starts a new series
    void onBatch(uint32_t startMs, uint32_t endMs)
    {
        if (mHavePrevBatch && startMs > mPrevBatchEndMs + kMaxBatchGapMs) {
            mPendingDiscontinuity = true;
        }
        mHavePrevBatch = true;
        mPrevBatchEndMs = endMs;
    }

    /**
     * @brief   Turn one online R-R report into an interval.
     * @return  false if the report is not a usable interval. The next one
     *          then starts a new series, because a beat is missing between
     *          them.
     */
    bool accept(float raw, int confidence, Interval &out)
    {
        const float ms = toMs(raw);
        if (ms == 0.0f) {
            mPendingDiscontinuity = true;
            return false;
        }

        out.rrMs = ms;
        out.discontinuity = mPendingDiscontinuity;
        out.artifactSuspect = confidence < mMinConfidence;
        mPendingDiscontinuity = false;
        return true;
    }

private:
    bool mPendingDiscontinuity = true;
    bool mHavePrevBatch = false;
    uint32_t mPrevBatchEndMs = 0;
    int mMinConfidence = 1;
};

} // namespace Hardware

#endif // PIXART_RR_FILTER_HPP
