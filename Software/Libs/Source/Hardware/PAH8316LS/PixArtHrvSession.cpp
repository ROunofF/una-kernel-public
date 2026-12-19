/**
 ******************************************************************************
 * @file    PixArtHrvSession.cpp
 * @brief   Beat-to-beat session on PixArt's HRV algorithm.
 ******************************************************************************
 */

#define LOG_MODULE_PRX      "PixArtHrv"
#define LOG_MODULE_LEVEL    LOG_LEVEL_INFO
#include "Logger.h"

#include "PixArtHrvSession.hpp"
#include "WristMotion.hpp"

#include <cmath>
#include <cstdlib>

extern "C" {
#include "pxialg_hrv_v3.h"
}

namespace Hardware {

namespace {
/// The firmware's printf has no %f: thousandths as an integer
long milli(float value)
{
    return static_cast<long>(value * 1000.0f);
}
} // namespace

size_t PixArtHrvSession::process(uint32_t startMs, uint32_t endMs, const uint32_t *ppgData,
                                 uint32_t ppgLength, uint8_t channelNum,
                                 const int16_t *accData, uint32_t accLength, float accRangeG,
                                 Beat (&out)[kMaxBeatsPerBatch])
{
    if (ppgData == nullptr || ppgLength == 0 || channelNum == 0) {
        return 0;
    }

    if (!mOpen) {
        // One attempt per session: a failure is retried after the next close()
        if (mOpenFailed || !open(startMs)) {
            return 0;
        }
    }

    // The algorithm measures over a fixed window and then stops reporting:
    // start a new window when this one is full. The next interval starts a
    // new series.
    size_t count = 0;
    if (startMs - mT0Ms >= kWindowSeconds * 1000u) {
        restart(startMs, out, count);
        if (!mOpen) {
            return count;
        }
    }

    mFilter.onBatch(startMs, endMs);

    // Wrist motion over this batch and the one before: a beat emitted now
    // happened within about a second, so it falls inside one of the two
    const float motionMg = WristMotion::levelMg(accData, accLength, accRangeG);
    mMotionMg = (motionMg > mThisBatchMotionMg) ? motionMg : mThisBatchMotionMg;   // max(previous, this)
    mThisBatchMotionMg = motionMg;
    ++mMotionBuckets[WristMotion::bucket(motionMg)];

    // The driver stores signed samples in a uint32_t buffer (HRD reads it as
    // int32_t): cast through int32_t, or a negative sample becomes ~4e9.
    const int32_t *samples = reinterpret_cast<const int32_t *>(ppgData);
    if (mBatchesLogged < kBatchesLoggedAtInfo) {
        ++mBatchesLogged;
        LOG_INFO("batch %lu samples x %u ch, %lu ms, first %ld, last %ld\n",
                 static_cast<unsigned long>(ppgLength), static_cast<unsigned>(channelNum),
                 static_cast<unsigned long>(endMs - startMs), static_cast<long>(samples[0]),
                 static_cast<long>(samples[(ppgLength - 1) * channelNum]));
    }

    for (uint32_t i = 0; i < ppgLength; ++i) {
        const uint32_t sampleMs = PixArtRrFilter::sampleTimeMs(startMs, endMs, i, ppgLength);
        const float t = static_cast<float>(sampleMs - mT0Ms) / 1000.0f;
        const int32_t sample = samples[i * channelNum];

        mRefiner.push(sampleMs, sample);
        while (mPendingCount > 0 && mRefiner.covers(mPending[0].anchorMs, mPending[0].halfWindowMs)) {
            emitFirstPending(out, count);
        }

        HHRVProcess(1, static_cast<float>(sample), t);

        if (HHRVGetOnlineRRIReportFlag() == 0) {
            continue;
        }

        // HHRVGetOnlineRRI() is not the interval: on the watch it climbs
        // from ~260 to ~1250 ms across each window and resets, while the
        // reports themselves come once per beat, at the right times. So the
        // interval is taken from the algorithm's beat time points, checked
        // against the time between reports; if they disagree, the time
        // between reports is used. Both are whole samples (50 ms steps), so
        // the beat is then timed between samples on the PPG itself (see
        // finishBeat).
        const float rri = HHRVGetOnlineRRI();
        const float timePoint = HHRVGetOnlineRRITimePoint();
        const int confidence = HHRVGetOnlineRRIConfidenceLevel();

        float rawMs = 0.0f;
        if (mHavePrevReport) {
            const float gapMs = static_cast<float>(sampleMs - mPrevReportMs);
            const float pointMs = PixArtRrFilter::toMs(timePoint - mPrevTimePoint);
            if (pointMs > 0.0f && std::fabs(pointMs - gapMs) <= kMaxPointMismatchMs) {
                rawMs = pointMs;
                ++mFromTimePoints;
            } else {
                rawMs = gapMs;
                ++mFromReportGaps;
            }
        }
        mHavePrevReport = true;
        mPrevReportMs = sampleMs;
        mPrevTimePoint = timePoint;

        // Where to look for the beat on the PPG. The algorithm's time point is
        // no beat time (on the watch it is a running sum of its ramping RRI
        // value), and its reports lag the pulse by an unknown, varying delay.
        // Once a beat has been placed, the next one is predicted from it and
        // the algorithm's interval and searched for narrowly, so every beat
        // is timed on the same edge of the pulse. Until then, search most of
        // a period around the report: the steepest edge in it is the pulse's
        // systolic edge, whichever beat it belongs to.
        uint32_t anchorMs = sampleMs;
        uint32_t halfWindowMs = bootstrapHalfWindowMs(rawMs);
        bool predicted = false;
        if (mPrevBeatRefined && mPendingCount == 0 && rawMs > 0.0f) {
            const float ahead = mPrevBeat.fractionMs + rawMs;
            anchorMs = mPrevBeat.ms + static_cast<uint32_t>(static_cast<int32_t>(std::lround(ahead)));
            halfWindowMs = kPredictedHalfWindowMs;
            predicted = true;
        }

        if (mBeatsLogged < kBeatsLoggedAtInfo) {
            ++mBeatsLogged;
            LOG_INFO("RRI %ld/1000, conf %d, time point %ld/1000, t %ld/1000, n %d -> %ld ms, "
                     "anchor %ld ms back%s, motion %ld mg\n",
                     milli(rri), confidence, milli(timePoint), milli(t), HHRVGetRRINum(),
                     static_cast<long>(rawMs), static_cast<long>(static_cast<int32_t>(sampleMs - anchorMs)),
                     predicted ? " (predicted)" : "", static_cast<long>(motionMg));
        } else {
            LOG_DEBUG("RRI %ld/1000, time point %ld/1000 -> %ld ms\n", milli(rri), milli(timePoint),
                      static_cast<long>(rawMs));
        }

        if (mPendingCount == kMaxPending) {
            emitFirstPending(out, count);   // should not happen: the window is short
        }
        Pending &pending = mPending[mPendingCount++];
        pending.anchorMs = anchorMs;
        pending.halfWindowMs = halfWindowMs;
        pending.rawMs = rawMs;
        pending.confidence = confidence;
    }

    return count;
}

uint32_t PixArtHrvSession::bootstrapHalfWindowMs(float rawMs)
{
    // Most of a period, but short of half of it, so the window holds the
    // edge of one pulse only
    if (rawMs <= 0.0f) {
        return kBootstrapHalfWindowMs;
    }
    const uint32_t fromInterval = static_cast<uint32_t>(rawMs * 0.45f);
    if (fromInterval < kMinBootstrapHalfWindowMs) {
        return kMinBootstrapHalfWindowMs;
    }
    return (fromInterval < kBootstrapHalfWindowMs) ? fromInterval : kBootstrapHalfWindowMs;
}

float PixArtHrvSession::finishBeat(const Pending &pending, uint32_t &endMs)
{
    PpgBeatRefiner::Time beat {};
    const bool refined = mRefiner.refine(pending.anchorMs, pending.halfWindowMs, beat);

    float rrMs = pending.rawMs;   // 0: the first report after an open only marks a beat
    bool useRefined = false;
    float refinedMs = 0.0f;
    if (refined && mPrevBeatRefined && pending.rawMs > 0.0f) {
        refinedMs = PpgBeatRefiner::intervalMs(mPrevBeat, beat);
        // The refined beat must be the same beat the algorithm reported
        if (std::fabs(refinedMs - pending.rawMs) <= kMaxRefineMismatchMs) {
            rrMs = refinedMs;
            useRefined = true;
        }
    }

    if (pending.rawMs > 0.0f) {
        if (useRefined) {
            ++mRefinedCount;
            // RMSSD both ways over the same pairs, for the window summary
            if (mHavePrevPair) {
                const float dRaw = pending.rawMs - mPrevPairRawMs;
                const float dRefined = rrMs - mPrevPairRefinedMs;
                mSumSqRaw += dRaw * dRaw;
                mSumSqRefined += dRefined * dRefined;
                ++mPairs;
            }
            mHavePrevPair = true;
            mPrevPairRawMs = pending.rawMs;
            mPrevPairRefinedMs = rrMs;
        } else {
            ++mUnrefinedCount;
            mHavePrevPair = false;
        }
    }

    if (mRefineLogged < kRefineLoggedAtInfo && pending.rawMs > 0.0f) {
        ++mRefineLogged;
        LOG_INFO("beat: raw %ld ms, refined %ld/1000 ms (%s), polarity %d\n",
                 static_cast<long>(pending.rawMs), milli(refinedMs),
                 useRefined ? "used" : (refined ? "mismatch" : "none"), mRefiner.polarityVotes());
    }

    mPrevBeatRefined = refined;
    if (refined) {
        mPrevBeat = beat;
        endMs = beat.ms + static_cast<uint32_t>(static_cast<int32_t>(std::lround(beat.fractionMs)));
    } else {
        endMs = pending.anchorMs;
    }
    return rrMs;
}

void PixArtHrvSession::emitFirstPending(Beat (&out)[kMaxBeatsPerBatch], size_t &count)
{
    const Pending pending = mPending[0];
    for (size_t i = 1; i < mPendingCount; ++i) {
        mPending[i - 1] = mPending[i];
    }
    --mPendingCount;

    uint32_t endMs = 0;
    const float rrMs = finishBeat(pending, endMs);
    if (rrMs == 0.0f) {
        return;
    }

    PixArtRrFilter::Interval interval {};
    if (!mFilter.accept(rrMs, pending.confidence, interval)) {
        return;
    }

    if (count == kMaxBeatsPerBatch) {
        LOG_WARNING("More than %u beats in one batch\n", static_cast<unsigned>(kMaxBeatsPerBatch));
        return;
    }

    const bool moving = mMotionMg >= kMotionSuspectMg;
    if (moving) {
        ++mMotionFlagged;
    }

    Beat &beat = out[count++];
    beat.rrMs            = interval.rrMs;
    beat.endMs           = endMs;
    beat.confidence      = pending.confidence;
    beat.discontinuity   = interval.discontinuity;
    beat.artifactSuspect = interval.artifactSuspect || moving;
}

void PixArtHrvSession::logWindowSummary(const char *why)
{
    const float rmssdRaw = (mPairs > 0) ? std::sqrt(mSumSqRaw / static_cast<float>(mPairs)) : 0.0f;
    const float rmssdRefined = (mPairs > 0) ? std::sqrt(mSumSqRefined / static_cast<float>(mPairs)) : 0.0f;
    LOG_INFO("%s: %lu from time points, %lu from report gaps; %lu refined, %lu not; "
             "RMSSD raw %ld/1000, refined %ld/1000 over %lu pairs; polarity %d\n",
             why, static_cast<unsigned long>(mFromTimePoints), static_cast<unsigned long>(mFromReportGaps),
             static_cast<unsigned long>(mRefinedCount), static_cast<unsigned long>(mUnrefinedCount),
             milli(rmssdRaw), milli(rmssdRefined), static_cast<unsigned long>(mPairs),
             mRefiner.polarityVotes());
    LOG_INFO("%s: motion batches <5/<10/<20/<50/more mg: %lu/%lu/%lu/%lu/%lu; %lu beats flagged moving\n", why,
             static_cast<unsigned long>(mMotionBuckets[0]), static_cast<unsigned long>(mMotionBuckets[1]),
             static_cast<unsigned long>(mMotionBuckets[2]), static_cast<unsigned long>(mMotionBuckets[3]),
             static_cast<unsigned long>(mMotionBuckets[4]), static_cast<unsigned long>(mMotionFlagged));
    for (uint32_t &bucket : mMotionBuckets) {
        bucket = 0;
    }
    mMotionFlagged = 0;
    mFromTimePoints = 0;
    mFromReportGaps = 0;
    mRefinedCount = 0;
    mUnrefinedCount = 0;
    mSumSqRaw = 0.0f;
    mSumSqRefined = 0.0f;
    mPairs = 0;
}

void PixArtHrvSession::logVendorState(const char *why)
{
    LOG_INFO("%s at %d Hz: %d intervals, RMSSD %ld/1000, HR %d, avg HR %d, ready %d, noise %ld/1000, "
             "RRI quality %ld/1000, stability %ld/1000\n",
             why, mSampleRateHz, HHRVGetRRINum(), milli(HHRVGetRMSSD()), HHRVGetHR(), HHRVGetHRAvg(),
             HHRVGetReadyFlag(), milli(HHRVGetNoiseRate()), milli(HHRVGetRRIQuality()),
             milli(HHRVGetRRIStability()));
}

void PixArtHrvSession::close()
{
    mOpenFailed = false;

    if (!mOpen) {
        return;
    }

    logVendorState("closing");
    logWindowSummary("closing");
    mOpen = false;
    HHRVClose();
    std::free(mpAlgBuffer);
    mpAlgBuffer = nullptr;
    mPendingCount = 0;
    mRefiner.reset();
    mPrevBeatRefined = false;
    mHavePrevPair = false;
    LOG_INFO("closed\n");
}

bool PixArtHrvSession::open(uint32_t startMs)
{
    const int size = HHRVGetMemorySize(0, kWindowSeconds, mSampleRateHz);
    LOG_INFO("version %d, memory %d bytes at %d Hz, window %d s\n", HHRVGetVersion(), size, mSampleRateHz,
             kWindowSeconds);
    if (size <= 0) {
        mOpenFailed = true;
        return false;
    }

    mpAlgBuffer = std::malloc(static_cast<size_t>(size));
    if (mpAlgBuffer == nullptr) {
        LOG_ERROR("no memory for the HRV algorithm (%d bytes)\n", size);
        mOpenFailed = true;
        return false;
    }

    const int ret = HHRVOpen(mpAlgBuffer);
    LOG_INFO("HHRVOpen returned %d\n", ret);
    if (ret < 0) {
        std::free(mpAlgBuffer);
        mpAlgBuffer = nullptr;
        mOpenFailed = true;
        return false;
    }

    mOpen = true;
    mT0Ms = startMs;
    mBeatsLogged = 0;
    mBatchesLogged = 0;
    mRefineLogged = 0;
    mHavePrevReport = false;
    mFromTimePoints = 0;
    mFromReportGaps = 0;
    mRefinedCount = 0;
    mUnrefinedCount = 0;
    mSumSqRaw = 0.0f;
    mSumSqRefined = 0.0f;
    mPairs = 0;
    mPendingCount = 0;
    mRefiner.reset();
    mPrevBeatRefined = false;
    mHavePrevPair = false;
    mThisBatchMotionMg = 0.0f;
    mMotionMg = 0.0f;
    for (uint32_t &bucket : mMotionBuckets) {
        bucket = 0;
    }
    mMotionFlagged = 0;
    // The algorithm's confidence read 0 for every beat on the watch: don't
    // mark beats suspect on it until its scale is known
    mFilter.setMinConfidence(0);
    mFilter.reset();
    return true;
}

void PixArtHrvSession::restart(uint32_t startMs, Beat (&out)[kMaxBeatsPerBatch], size_t &count)
{
    logVendorState("window full");
    // Beats already reported belong to the old series: finish them first
    while (mPendingCount > 0) {
        emitFirstPending(out, count);
    }
    logWindowSummary("window");
    mHavePrevReport = false;

    // Try a reset first: it may keep the algorithm's filters warm and skip
    // the ~13 s it takes to lock on again after a close and open
    const int resetRet = HHRVReset();
    LOG_INFO("HHRVReset returned %d\n", resetRet);
    if (resetRet < 0) {
        HHRVClose();
        const int ret = HHRVOpen(mpAlgBuffer);
        if (ret < 0) {
            LOG_ERROR("HHRVOpen returned %d on restart\n", ret);
            std::free(mpAlgBuffer);
            mpAlgBuffer = nullptr;
            mOpen = false;
            mOpenFailed = true;
            return;
        }
    }
    mT0Ms = startMs;
    mFilter.reset();
}

} // namespace Hardware
