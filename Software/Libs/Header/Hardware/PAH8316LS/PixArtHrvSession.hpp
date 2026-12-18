/**
 ******************************************************************************
 * @file    PixArtHrvSession.hpp
 * @brief   Beat-to-beat session on PixArt's HRV algorithm (V3131): feeds it
 *          the PPG batches the heart-rate session already receives and reads
 *          back the online R-R intervals.
 ******************************************************************************
 *
 * Runs on the PPG stream as the chip delivers it for heart rate (register
 * profile 1, 20 Hz, one channel). It never starts the PPG or changes the
 * register profile: PAH8316LS only feeds it while the PPG is already running
 * for a heart-rate consumer, so an RR_INTERVAL subscriber adds work to a
 * running source and never creates demand on its own.
 *
 * PixArt documents the HRV library only through its header. The units of the
 * time argument and of the R-R value are taken as seconds and milliseconds,
 * PixArtRrFilter accepts either unit for R-R, and the session logs what the
 * library returns so that both can be checked on a watch.
 *
 ******************************************************************************
 */

#ifndef PIXART_HRV_SESSION_HPP
#define PIXART_HRV_SESSION_HPP

#include "PixArtRrFilter.hpp"

#include <cstddef>
#include <cstdint>

namespace Hardware {

class PixArtHrvSession
{
public:
    struct Beat {
        float    rrMs;            ///< The interval, ms
        uint32_t endMs;           ///< OS time of the sample at which it was reported
        int      confidence;      ///< The algorithm's confidence, unscaled
        bool     discontinuity;   ///< First interval of a series
        bool     artifactSuspect; ///< Confidence below the filter's threshold
    };

    /// Beats one batch can report: a 1 s batch at 240 bpm holds 4
    static constexpr size_t kMaxBeatsPerBatch = 8;

    /**
     * @brief   Run the algorithm on one batch. The first batch after close()
     *          opens a new session.
     * @param   startMs     OS time of the batch's first sample
     * @param   endMs       OS time just after its last sample
     * @param   ppgData     channelNum * ppgLength samples, channels interleaved
     * @param   ppgLength   Samples per channel
     * @param   channelNum  Channels; only the first is used
     * @param   out         Receives the beats the batch completed
     * @return  Number of beats written to out
     */
    size_t process(uint32_t startMs, uint32_t endMs, const uint32_t *ppgData,
                   uint32_t ppgLength, uint8_t channelNum,
                   Beat (&out)[kMaxBeatsPerBatch]);

    /// End the session, if one is open, and release the algorithm's memory
    void close();

    bool isOpen() const { return mOpen; }

private:
    /// Sample rate of the heart-rate register profile the session runs on
    static constexpr int kSampleRateHz = 20;
    /// Largest gap between the time-point interval and the time between
    /// reports for the time points to be trusted, ms (two samples)
    static constexpr float kMaxPointMismatchMs = 100.0f;
    /// Analysis window passed to HHRVGetMemorySize, s. The algorithm stops
    /// reporting when its window is full, and each restart loses several
    /// seconds of beats while it locks on again, so the window is long. In
    /// the mode used here (first argument 0) the memory does not depend on
    /// the window: about 3.7 KB at 20 Hz.
    static constexpr int kWindowSeconds = 300;
    /// Beats logged at INFO after each open, to check the units on a watch
    static constexpr uint32_t kBeatsLoggedAtInfo = 300;
    /// Batches whose sample range is logged after each open
    static constexpr uint32_t kBatchesLoggedAtInfo = 5;

    void *mpAlgBuffer = nullptr;
    bool mOpen = false;
    bool mOpenFailed = false;
    uint32_t mT0Ms = 0;
    uint32_t mBeatsLogged = 0;
    uint32_t mBatchesLogged = 0;
    bool     mHavePrevReport = false;
    uint32_t mPrevReportMs = 0;
    float    mPrevTimePoint = 0.0f;
    uint32_t mFromTimePoints = 0;
    uint32_t mFromReportGaps = 0;
    PixArtRrFilter mFilter;

    bool open(uint32_t startMs);
    /// Start a new analysis window on the same buffer
    void restart(uint32_t startMs);
};

} // namespace Hardware

#endif // PIXART_HRV_SESSION_HPP
