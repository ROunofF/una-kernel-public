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

    mFilter.onBatch(startMs, endMs);

    size_t count = 0;
    for (uint32_t i = 0; i < ppgLength; ++i) {
        const uint32_t sampleMs = PixArtRrFilter::sampleTimeMs(startMs, endMs, i, ppgLength);
        const float t = static_cast<float>(sampleMs - mT0Ms) / 1000.0f;

        HHRVProcess(1, static_cast<float>(ppgData[i * channelNum]), t);

        if (HHRVGetOnlineRRIReportFlag() == 0) {
            continue;
        }

        const float raw = HHRVGetOnlineRRI();
        const int confidence = HHRVGetOnlineRRIConfidenceLevel();

        if (mBeatsLogged < kBeatsLoggedAtInfo) {
            ++mBeatsLogged;
            LOG_INFO("RRI raw %ld/1000, conf %d, time point %ld/1000, t %ld/1000\n",
                     milli(raw), confidence, milli(HHRVGetOnlineRRITimePoint()), milli(t));
        } else {
            LOG_DEBUG("RRI raw %ld/1000, conf %d\n", milli(raw), confidence);
        }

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
    mFilter.reset();
    return true;
}

} // namespace Hardware
