/**
 ******************************************************************************
 * @file    PpgBeatRefiner.hpp
 * @brief   Times a PPG beat between samples: the steepest point of the pulse
 *          edge near a coarse beat time, placed by a parabola through the
 *          slope at three samples.
 ******************************************************************************
 *
 * Pure: no OS, no vendor library, so the host tests cover it.
 *
 * At the heart-rate profile's 20 Hz, a beat time rounded to a sample is off
 * by up to 25 ms, which adds about 30 ms of noise to RMSSD. The PixArt HRV
 * algorithm's beat times are rounded that way. This class keeps the last few
 * seconds of samples and, given such a coarse time, finds the sample where
 * the pulse edge is steepest within a search window, then interpolates the
 * slope's peak between samples.
 *
 * The sensor's polarity is not assumed: the systolic edge is the steepest
 * edge of a pulse, so each beat votes for the sign whose slope is larger,
 * and the vote picks the sign once it is clear.
 *
 ******************************************************************************
 */

#ifndef PPG_BEAT_REFINER_HPP
#define PPG_BEAT_REFINER_HPP

#include <cstddef>
#include <cstdint>

namespace Hardware {

class PpgBeatRefiner
{
public:
    /// Samples kept: 6.4 s at 20 Hz
    static constexpr size_t kCapacity = 128;
    /// Two samples further apart than this are not neighbours (samples lost)
    static constexpr uint32_t kMaxSpacingMs = 150;
    /// Votes for one polarity before it is used for every beat
    static constexpr int kPolaritySettled = 3;
    /// Votes kept at most, so a lasting flip is followed
    static constexpr int kPolarityMaxVotes = 8;

    /// A beat time: whole OS milliseconds plus a fraction, so that the
    /// difference of two keeps sub-millisecond precision whatever the uptime
    struct Time {
        uint32_t ms;
        float    fractionMs;
    };

    /// Interval between two beat times, ms
    static float intervalMs(const Time &from, const Time &to)
    {
        return static_cast<float>(static_cast<int32_t>(to.ms - from.ms)) +
               (to.fractionMs - from.fractionMs);
    }

    /// Forget every sample and the polarity
    void reset()
    {
        mCount = 0;
        mNext = 0;
        mPolarityVotes = 0;
    }

    /// Add the next sample, in time order
    void push(uint32_t timeMs, int32_t value)
    {
        mTimes[mNext] = timeMs;
        mValues[mNext] = value;
        mNext = (mNext + 1) % kCapacity;
        if (mCount < kCapacity) {
            ++mCount;
        }
    }

    size_t size() const { return mCount; }

    /// True once the samples reach past the search window around anchorMs,
    /// with the two samples the slope and the parabola need beyond it
    bool covers(uint32_t anchorMs, uint32_t halfWindowMs) const
    {
        if (mCount < 5) {
            return false;
        }
        const uint32_t newest = timeAt(mCount - 1);
        return static_cast<int32_t>(newest - (anchorMs + halfWindowMs)) >=
               static_cast<int32_t>(2 * kMaxSpacingMs);
    }

    /**
     * @brief   The time of the steepest pulse edge within anchorMs +/-
     *          halfWindowMs, between samples.
     * @return  false if the window holds no usable edge (too few samples,
     *          samples lost, or a flat signal); out is then unchanged.
     */
    bool refine(uint32_t anchorMs, uint32_t halfWindowMs, Time &out)
    {
        // The slope at sample i is x[i+1] - x[i-1]; the parabola needs the
        // slope at i-1 and i+1, so i runs from 2 to count-3
        if (mCount < 5) {
            return false;
        }

        int32_t bestRise = 0;
        int32_t bestFall = 0;
        size_t  riseAt = 0;
        size_t  fallAt = 0;
        for (size_t i = 2; i + 2 < mCount; ++i) {
            const int32_t fromAnchor = static_cast<int32_t>(timeAt(i) - anchorMs);
            if (fromAnchor < -static_cast<int32_t>(halfWindowMs) ||
                fromAnchor > static_cast<int32_t>(halfWindowMs)) {
                continue;
            }
            if (!contiguous(i)) {
                continue;   // a slope across lost samples is not an edge
            }
            const int32_t slope = slopeAt(i);
            if (slope > bestRise) {
                bestRise = slope;
                riseAt = i;
            }
            if (-slope > bestFall) {
                bestFall = -slope;
                fallAt = i;
            }
        }
        if (riseAt == 0 && fallAt == 0) {
            return false;   // nothing in the window, or a flat signal
        }

        // Vote, then use the settled polarity, or this beat's own until then
        const bool riseThisBeat = bestRise >= bestFall;
        mPolarityVotes += riseThisBeat ? 1 : -1;
        if (mPolarityVotes > kPolarityMaxVotes) {
            mPolarityVotes = kPolarityMaxVotes;
        } else if (mPolarityVotes < -kPolarityMaxVotes) {
            mPolarityVotes = -kPolarityMaxVotes;
        }
        bool rise = riseThisBeat;
        if (mPolarityVotes >= kPolaritySettled) {
            rise = true;
        } else if (mPolarityVotes <= -kPolaritySettled) {
            rise = false;
        }

        const size_t i = rise ? riseAt : fallAt;
        if (i == 0) {
            return false;   // the settled polarity has no edge here
        }

        const float sign = rise ? 1.0f : -1.0f;
        const float y0 = sign * static_cast<float>(slopeAt(i - 1));
        const float y1 = sign * static_cast<float>(slopeAt(i));
        const float y2 = sign * static_cast<float>(slopeAt(i + 1));
        float offset = 0.0f;   // in samples
        const float curve = y0 - 2.0f * y1 + y2;
        if (curve < 0.0f) {
            offset = 0.5f * (y0 - y2) / curve;
            if (offset > 0.5f) {
                offset = 0.5f;
            } else if (offset < -0.5f) {
                offset = -0.5f;
            }
        }

        const uint32_t ti = timeAt(i);
        const float step = (offset >= 0.0f)
                               ? static_cast<float>(timeAt(i + 1) - ti)
                               : static_cast<float>(ti - timeAt(i - 1));
        out.ms = ti;
        out.fractionMs = offset * step;
        return true;
    }

    /// Current polarity vote: positive for a rising edge, negative for falling
    int polarityVotes() const { return mPolarityVotes; }

private:
    uint32_t mTimes[kCapacity] = {};
    int32_t  mValues[kCapacity] = {};
    size_t   mCount = 0;
    size_t   mNext = 0;
    int      mPolarityVotes = 0;

    /// i counts from the oldest sample kept
    size_t slot(size_t i) const { return (mNext + kCapacity - mCount + i) % kCapacity; }
    uint32_t timeAt(size_t i) const { return mTimes[slot(i)]; }
    int32_t valueAt(size_t i) const { return mValues[slot(i)]; }
    int32_t slopeAt(size_t i) const { return valueAt(i + 1) - valueAt(i - 1); }

    /// True if samples i-2 to i+2, which the slope and the parabola at i
    /// use, have no samples lost between them
    bool contiguous(size_t i) const
    {
        for (size_t j = i - 2; j < i + 2; ++j) {
            if (timeAt(j + 1) - timeAt(j) > kMaxSpacingMs) {
                return false;
            }
        }
        return true;
    }
};

} // namespace Hardware

#endif // PPG_BEAT_REFINER_HPP
