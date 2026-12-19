/**
 ******************************************************************************
 * @file    WristMotion.hpp
 * @brief   How much the wrist moved during one PPG batch, from the
 *          accelerometer samples that come with it.
 ******************************************************************************
 *
 * Pure: no OS, so the host tests cover it.
 *
 * The level is the mean change in acceleration between successive samples,
 * in milli-g. Gravity and the watch's orientation cancel out, so a still
 * wrist reads a few mg of sensor noise whatever way it lies, while typing,
 * a mouse or walking read tens to hundreds. Optical beat detection fails
 * under that motion: the tendons and the band move the light path in a
 * rhythm the pulse detector can lock onto.
 *
 ******************************************************************************
 */

#ifndef WRIST_MOTION_HPP
#define WRIST_MOTION_HPP

#include <cmath>
#include <cstdint>

namespace Hardware {

class WristMotion
{
public:
    /**
     * @brief   Mean change between successive samples, mg.
     * @param   xyz         count x, y, z triples, raw counts
     * @param   count       Samples
     * @param   rangeG      Full scale of the raw counts, +/- g
     * @return  0 with fewer than two samples
     */
    static float levelMg(const int16_t *xyz, uint32_t count, float rangeG)
    {
        if (xyz == nullptr || count < 2 || rangeG <= 0.0f) {
            return 0.0f;
        }
        const float mgPerCount = rangeG * 1000.0f / 32768.0f;
        float sum = 0.0f;
        for (uint32_t i = 1; i < count; ++i) {
            const float dx = static_cast<float>(xyz[3 * i] - xyz[3 * (i - 1)]);
            const float dy = static_cast<float>(xyz[3 * i + 1] - xyz[3 * (i - 1) + 1]);
            const float dz = static_cast<float>(xyz[3 * i + 2] - xyz[3 * (i - 1) + 2]);
            sum += std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        return sum * mgPerCount / static_cast<float>(count - 1);
    }

    /// Bucket of a level for the window summary: <5, <10, <20, <50, >=50 mg
    static constexpr int kBuckets = 5;
    static int bucket(float levelMg)
    {
        if (levelMg < 5.0f) {
            return 0;
        }
        if (levelMg < 10.0f) {
            return 1;
        }
        if (levelMg < 20.0f) {
            return 2;
        }
        if (levelMg < 50.0f) {
            return 3;
        }
        return 4;
    }
};

} // namespace Hardware

#endif // WRIST_MOTION_HPP
