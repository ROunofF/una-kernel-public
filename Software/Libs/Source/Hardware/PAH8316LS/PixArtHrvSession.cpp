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
    if (startMs - mT0Ms >= kWindowSeconds * 1000u) {
        restart(startMs);
        if (!mOpen) {
            return 0;
        }
    }

    mFilter.onBatch(startMs, endMs);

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

    size_t count = 0;
    for (uint32_t i = 0; i < ppgLength; ++i) {
        const uint32_t sampleMs = PixArtRrFilter::sampleTimeMs(startMs, endMs, i, ppgLength);
        const float t = static_cast<float>(sampleMs - mT0Ms) / 1000.0f;

        HHRVProcess(1, static_cast<float>(samples[i * channelNum]), t);

        if (HHRVGetOnlineRRIReportFlag() == 0) {
            continue;
        }

        // HHRVGetOnlineRRI() is not the interval: on the watch it climbs
        // from ~260 to ~1250 ms across each window and resets, while the
        // reports themselves come once per beat, at the right times. So the
        // interval is taken from the algorithm's beat time points, checked
        // against the time between reports; if they disagree, the time
        // between reports is used (one-sample, 50 ms, resolution).
        const float rri = HHRVGetOnlineRRI();
        const float timePoint = HHRVGetOnlineRRITimePoint();
        const int confidence = HHRVGetOnlineRRIConfidenceLevel();

        float rrMs = 0.0f;
        if (mHavePrevReport) {
            const float gapMs = static_cast<float>(sampleMs - mPrevReportMs);
            const float pointMs = PixArtRrFilter::toMs(timePoint - mPrevTimePoint);
            if (pointMs > 0.0f && std::fabs(pointMs - gapMs) <= kMaxPointMismatchMs) {
                rrMs = pointMs;
                ++mFromTimePoints;
            } else {
                rrMs = gapMs;
                ++mFromReportGaps;
            }
        }
        mHavePrevReport = true;
        mPrevReportMs = sampleMs;
        mPrevTimePoint = timePoint;

        if (mBeatsLogged < kBeatsLoggedAtInfo) {
            ++mBeatsLogged;
            LOG_INFO("RRI %ld/1000, conf %d, time point %ld/1000, t %ld/1000, n %d -> %ld ms\n",
                     milli(rri), confidence, milli(timePoint), milli(t), HHRVGetRRINum(),
                     static_cast<long>(rrMs));
        } else {
            LOG_DEBUG("RRI %ld/1000, time point %ld/1000 -> %ld ms\n", milli(rri), milli(timePoint),
                      static_cast<long>(rrMs));
        }

        if (rrMs == 0.0f) {
            continue;   // the first report after an open only marks a beat
        }

        const float raw = rrMs;
        PixArtRrFilter::Interval interval {};
        if (!mFilter.accept(raw, confidence, interval)) {
            continue;
        }

        if (count == kMaxBeatsPerBatch) {
            LOG_WARNING("More than %u beats in one batch\n", static_cast<unsigned>(kMaxBeatsPerBatch));
            continue;
        }

        Beat &beat = out[count++];
        beat.rrMs            = interval.rrMs;
        beat.endMs           = sampleMs;
        beat.confidence      = confidence;
        beat.discontinuity   = interval.discontinuity;
        beat.artifactSuspect = interval.artifactSuspect;
    }

    return count;
}

void PixArtHrvSession::close()
{
    mOpenFailed = false;

    if (!mOpen) {
        return;
    }

    mOpen = false;
    HHRVClose();
    std::free(mpAlgBuffer);
    mpAlgBuffer = nullptr;
    LOG_INFO("closed\n");
}

bool PixArtHrvSession::open(uint32_t startMs)
{
    const int size = HHRVGetMemorySize(0, kWindowSeconds, kSampleRateHz);
    LOG_INFO("version %d, memory %d bytes at %d Hz\n", HHRVGetVersion(), size, kSampleRateHz);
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
    mHavePrevReport = false;
    mFromTimePoints = 0;
    mFromReportGaps = 0;
    // The algorithm's confidence read 0 for every beat on the watch: don't
    // mark beats suspect on it until its scale is known
    mFilter.setMinConfidence(0);
    mFilter.reset();
    return true;
}

void PixArtHrvSession::restart(uint32_t startMs)
{
    LOG_INFO("window full: %d intervals, RMSSD %ld/1000; %lu from time points, %lu from report gaps; restarting\n",
             HHRVGetRRINum(), milli(HHRVGetRMSSD()), static_cast<unsigned long>(mFromTimePoints),
             static_cast<unsigned long>(mFromReportGaps));
    mFromTimePoints = 0;
    mFromReportGaps = 0;
    mHavePrevReport = false;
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
    mT0Ms = startMs;
    mFilter.reset();
}

} // namespace Hardware
