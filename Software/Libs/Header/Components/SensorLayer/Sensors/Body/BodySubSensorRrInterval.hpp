/**
 ******************************************************************************
 * @file    BodySubSensorRrInterval.hpp
 * @brief   SubSensor for RR_INTERVAL (beat-to-beat intervals), wrist source.
 *
 * Event based: one frame per beat, in the layout of
 * SDK::SensorDataParser::RrInterval. A subscriber does not start the PPG:
 * SensorBody leaves the chip mode to the heart-rate sub-sensors and only
 * asks the chip for intervals while this one has a subscriber, so frames
 * arrive only while something else keeps the PPG running.
 ******************************************************************************
 */

#ifndef BODY_SUB_SENSOR_RR_INTERVAL_HPP
#define BODY_SUB_SENSOR_RR_INTERVAL_HPP

#include "SensorLayer/Core/ISubSensor.hpp"
#include "SensorLayer/Core/ISensor.hpp"
#include "OS.hpp"

#include <atomic>
#include <cstdint>

namespace Sensor
{

class BodySubSensorRrInterval : public Sensor::ISubSensor,
                                public Interface::ISensor
{
public:
    BodySubSensorRrInterval(Sensor::ISensorDriverCtrl& ctrl);
    ~BodySubSensorRrInterval() override = default;

    // ISubSensor
    Sensor::Driver& getDriver()                override;
    bool            isActive()                 override;
    float           start(float period)        override;
    void            stop()                     override;
    const char*     getDescription()           override;

    // ISensor
    void sensorRefresh() override;

    /**
     * @brief   Queue one optical interval for publishing.
     * @param   rrMs             The interval, ms
     * @param   endTimestampMs   OS time at which it ended
     * @param   discontinuity    First interval of a series
     * @param   artifactSuspect  The algorithm doubts it
     */
    void pushOptical(float rrMs, uint32_t endTimestampMs,
                     bool discontinuity, bool artifactSuspect);

private:
    struct Beat {
        float    rrMs;
        uint32_t timestamp;
        uint32_t flags;
    };

    /// Beats held between two sensor-layer sweeps; a sweep follows each push
    static constexpr uint32_t kQueueLength = 8;

    void publish(const Beat& beat);

    Sensor::Driver                  mDriver;
    OS::Queue<Beat, kQueueLength>   mQueue;
    std::atomic<bool>               mActive { false };
    /// A beat was dropped on a full queue: the next one starts a new series
    std::atomic<bool>               mDropped { false };
};

} // namespace Sensor

#endif // BODY_SUB_SENSOR_RR_INTERVAL_HPP
