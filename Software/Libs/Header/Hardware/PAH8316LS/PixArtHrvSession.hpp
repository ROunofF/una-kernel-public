/**
 ******************************************************************************
 * @file    PixArtHrvSession.hpp
 * @brief   Beat-to-beat session on PixArt's HRV algorithm (V3131): feeds it
 *          the PPG batches the heart-rate session already receives and reads
 *          back the online R-R intervals.
 ******************************************************************************
 *
 * Runs on the PPG stream the heart-rate session also receives. While an
 * RR_INTERVAL subscriber is active, PAH8316LS runs that PPG on PixArt's HRV
 * register profile (3: 25 Hz, one green channel) instead of the heart-rate
 * profile (1: 20 Hz); setSampleRateHz() tells the session which. It never
 * starts the PPG: an RR_INTERVAL subscriber adds work to a running source
 * and never creates demand on its own.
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
#include "PpgBeatRefiner.hpp"

#include <cstddef>
#include <cstdint>

namespace Hardware {

class PixArtHrvSession
{
public:
    struct Beat {
        float    rrMs;            ///< The interval, ms
        uint32_t endMs;           ///< OS time of the beat that ends the interval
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
     * @param   accData     accLength x, y, z accelerometer triples for the batch
     * @param   accLength   Accelerometer samples
     * @param   accRangeG   Full scale of the accelerometer counts, +/- g
     * @param   out         Receives the beats the batch completed
     * @return  Number of beats written to out
     */
    size_t process(uint32_t startMs, uint32_t endMs, const uint32_t *ppgData,
                   uint32_t ppgLength, uint8_t channelNum,
                   const int16_t *accData, uint32_t accLength, float accRangeG,
                   Beat (&out)[kMaxBeatsPerBatch]);

    /// End the session, if one is open, and release the algorithm's memory
    void close();

    bool isOpen() const { return mOpen; }

    /// PPG sample rate the next session opens at (20 Hz HR profile, 25 Hz
    /// HRV profile). Takes effect at the next open.
    void setSampleRateHz(int rateHz) { mSampleRateHz = rateHz; }

private:
    /// Sample rate of the register profile the session runs on
    int mSampleRateHz = 20;
    /// Largest gap between the time-point interval and the time between
    /// reports for the time points to be trusted, ms (two samples)
    static constexpr float kMaxPointMismatchMs = 100.0f;
    /// Analysis window passed to HHRVGetMemorySize, s. The algorithm stops
    /// reporting when its window is full, and each restart loses ~9 s of
    /// beats while it locks on again (a reset does not avoid it), so the
    /// window is long. In the mode used here (first argument 0) the memory
    /// does not depend on the window: about 3.7 KB. Beat quality on the
    /// watch did not change with the time since the window opened.
    static constexpr int kWindowSeconds = 1800;
    /// Beats logged at INFO after each open, to check the units on a watch
    static constexpr uint32_t kBeatsLoggedAtInfo = 300;
    /// Refined beats logged at INFO after each open
    static constexpr uint32_t kRefineLoggedAtInfo = 30;
    /// Search window around the report until a beat has been placed, each
    /// side, ms: 0.45 of the interval, within these bounds
    static constexpr uint32_t kBootstrapHalfWindowMs = 450;
    static constexpr uint32_t kMinBootstrapHalfWindowMs = 150;
    /// Search window around a beat predicted from the last one, each side,
    /// ms: three samples at 25 Hz
    static constexpr uint32_t kPredictedHalfWindowMs = 120;
    /// Wrist motion at or above which a beat is marked ARTIFACT_SUSPECT, mg
    /// of mean change between 50 Hz accelerometer samples (still: ~2-3 mg)
    static constexpr float kMotionSuspectMg = 20.0f;
    /// Largest gap between the refined interval and the algorithm's for the
    /// refined one to be used, ms (one and a half samples)
    static constexpr float kMaxRefineMismatchMs = 75.0f;
    /// Beats waiting for the samples that follow them
    static constexpr size_t kMaxPending = 4;

    /// A reported beat waiting for the samples after it
    struct Pending {
        uint32_t anchorMs;      ///< The algorithm's time for the beat
        uint32_t halfWindowMs;  ///< Search window each side of it
        float    rawMs;         ///< The interval in whole samples; 0 marks a beat only
        int      confidence;
    };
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

    PpgBeatRefiner mRefiner;
    Pending  mPending[kMaxPending] = {};
    size_t   mPendingCount = 0;
    bool     mPrevBeatRefined = false;
    PpgBeatRefiner::Time mPrevBeat {};
    uint32_t mRefineLogged = 0;
    uint32_t mRefinedCount = 0;
    uint32_t mUnrefinedCount = 0;
    bool     mHavePrevPair = false;
    float    mPrevPairRawMs = 0.0f;
    float    mPrevPairRefinedMs = 0.0f;
    float    mSumSqRaw = 0.0f;
    float    mSumSqRefined = 0.0f;
    uint32_t mPairs = 0;
    float    mThisBatchMotionMg = 0.0f;
    float    mMotionMg = 0.0f;          ///< max of this batch and the one before
    uint32_t mMotionBuckets[5] = {};
    uint32_t mMotionFlagged = 0;

    bool open(uint32_t startMs);
    /// Start a new analysis window, after finishing the beats already reported
    void restart(uint32_t startMs, Beat (&out)[kMaxBeatsPerBatch], size_t &count);
    static uint32_t bootstrapHalfWindowMs(float rawMs);
    /// Time one reported beat between samples; returns its interval (0 if
    /// it only marks a beat) and the beat's time in endMs
    float finishBeat(const Pending &pending, uint32_t &endMs);
    /// Finish the oldest waiting beat and pass it through the filter to out
    void emitFirstPending(Beat (&out)[kMaxBeatsPerBatch], size_t &count);
    /// Log the window's counts and RMSSD both ways, then clear them
    void logWindowSummary(const char *why);
    /// Log the algorithm's own view of the window (call before a reset or close)
    void logVendorState(const char *why);
};

} // namespace Hardware

#endif // PIXART_HRV_SESSION_HPP
