/**
 ******************************************************************************
 * @file    BodySubSensorRrInterval.cpp
 * @brief   SubSensor for RR_INTERVAL (beat-to-beat intervals), wrist source.
 ******************************************************************************
 */

#define LOG_MODULE_PRX      "Body.Sub.RR"
#define LOG_MODULE_LEVEL    LOG_LEVEL_INFO
#include "Logger/Logger.h"

#include "SensorLayer/Sensors/Body/BodySubSensorRrInterval.hpp"
#include "SensorLayer/Core/SensorManager.hpp"
#include "SDK/SensorLayer/DataParsers/SensorDataParserRrInterval.hpp"

namespace Sensor
{

using RrParser = SDK::SensorDataParser::RrInterval;

BodySubSensorRrInterval::BodySubSensorRrInterval(Sensor::ISensorDriverCtrl& ctrl)
    : mDriver(*this,
              SDK::Sensor::Type::RR_INTERVAL,
              RrParser::getFieldsNumber(),
              ctrl,
              Sensor::Driver::Mode::EVENT_BASED)
{
    mQueue.init(LOG_MODULE_PRX);
}

Sensor::Driver& BodySubSensorRrInterval::getDriver()
{
    return mDriver;
}

bool BodySubSensorRrInterval::isActive()
{
    return mActive.load();
}

float BodySubSensorRrInterval::start(float period)
{
    LOG_INFO("start\n");
    mQueue.clear();
    mDropped.store(false);
    mActive.store(true);
    return period;
}

void BodySubSensorRrInterval::stop()
{
    LOG_INFO("stop\n");
    mActive.store(false);
}

const char* BodySubSensorRrInterval::getDescription()
{
    return "Beat-to-beat interval sensor";
}

void BodySubSensorRrInterval::sensorRefresh()
{
    Beat beat;
    while (mQueue.pop(beat, 0)) {
        publish(beat);
    }
}

void BodySubSensorRrInterval::pushOptical(float rrMs, uint32_t endTimestampMs,
                                          bool discontinuity, bool artifactSuspect)
{
    if (!isActive()) {
        return;
    }

    uint32_t flags = 0;
    if (discontinuity || mDropped.exchange(false)) {
        flags |= RrParser::DISCONTINUITY;
    }
    if (artifactSuspect) {
        flags |= RrParser::ARTIFACT_SUSPECT;
    }

    if (!mQueue.push(Beat{ rrMs, endTimestampMs, flags }, 0)) {
        LOG_WARNING("queue full, beat dropped\n");
        mDropped.store(true);
        return;
    }

    Sensor::Manager::getInstance().wake();
}

void BodySubSensorRrInterval::publish(const Beat& beat)
{
    auto& sample = mDriver.getDataSample();
    sample.setTimestamp(beat.timestamp);
    sample.f[RrParser::RR_MS]  = beat.rrMs;
    sample.u[RrParser::SOURCE] = static_cast<uint32_t>(RrParser::Source::OPTICAL);
    sample.u[RrParser::FLAGS]  = beat.flags;
    mDriver.pushDataSample();
}

} // namespace Sensor
