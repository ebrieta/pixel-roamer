#pragma once

#include <algorithm>
#include <cmath>
#include <stdint.h>

namespace solar {

struct SunPos { float lonDeg; float latDeg; };

namespace detail {
inline constexpr double radiansPerDegree = 0.017453292519943295;
inline constexpr int secondsPerDay = 86400;

inline int utcSecondsOfDay(int64_t epoch) {
    const int seconds = static_cast<int>(epoch % secondsPerDay);
    return seconds < 0 ? seconds + secondsPerDay : seconds;
}

inline double wrapLongitude(double degrees) {
    return std::remainder(degrees, 360.0);
}
}

inline SunPos subsolarPoint(int64_t utcEpochSec) {
    // Low-order solar ephemeris. Counting UTC days from J2000 incorporates
    // the day of year and leap days without converting to a calendar date.
    constexpr double j2000Epoch = 946728000.0;
    constexpr double obliquity = 23.439 * detail::radiansPerDegree;
    const double days = (static_cast<double>(utcEpochSec) - j2000Epoch) / detail::secondsPerDay;
    const double meanLon = detail::wrapLongitude(280.460 + 0.9856474 * days);
    const double anomaly = detail::wrapLongitude(357.528 + 0.9856003 * days)
                           * detail::radiansPerDegree;
    const double eclipticLon = (meanLon + 1.915 * std::sin(anomaly)
                               + 0.020 * std::sin(2.0 * anomaly)) * detail::radiansPerDegree;
    const double sinLon = std::sin(eclipticLon);
    const double declination = std::asin(std::sin(obliquity) * sinLon)
                               / detail::radiansPerDegree;
    const double rightAscension = std::atan2(std::cos(obliquity) * sinLon, std::cos(eclipticLon))
                                  / detail::radiansPerDegree;
    const double equationOfTime = detail::wrapLongitude(meanLon - rightAscension);
    const double utcDegrees = detail::utcSecondsOfDay(utcEpochSec) / 240.0;
    return {static_cast<float>(detail::wrapLongitude(180.0 - utcDegrees - equationOfTime)),
            static_cast<float>(declination)};
}

inline float sunDot(float lonDeg, float latDeg, float sinSunLat, float cosSunLat, float sunLonRad) {
    constexpr float radians = static_cast<float>(detail::radiansPerDegree);
    const float latRad = latDeg * radians;
    const float deltaLon = lonDeg * radians - sunLonRad;
    const float dot = std::sin(latRad) * sinSunLat
                      + std::cos(latRad) * cosSunLat * std::cos(deltaLon);
    return std::clamp(dot, -1.0f, 1.0f);
}

inline float sunDot(float lonDeg, float latDeg, const SunPos& sun) {
    constexpr float radians = static_cast<float>(detail::radiansPerDegree);
    const float sunLatRad = sun.latDeg * radians;
    return sunDot(lonDeg, latDeg, std::sin(sunLatRad), std::cos(sunLatRad), sun.lonDeg * radians);
}

enum class DayPhase : uint8_t { Night = 0, Twilight = 1, Day = 2 };

inline DayPhase phaseFromDot(float dot) {
    if (dot > 0.08f) return DayPhase::Day;
    if (dot < -0.10f) return DayPhase::Night;
    return DayPhase::Twilight;
}

struct LocalClock { int hour; int minute; DayPhase phase; bool valid; };

inline LocalClock localClockAt(int64_t utcEpochSec, float lonDeg, float latDeg, const SunPos& sun) {
    if (utcEpochSec < 1700000000 || !std::isfinite(lonDeg) || !std::isfinite(latDeg)) {
        return {0, 0, DayPhase::Night, false};
    }
    const int offsetHours = static_cast<int>(std::round(std::clamp(lonDeg, -180.0f, 180.0f) / 15.0f));
    const int utcMinutes = detail::utcSecondsOfDay(utcEpochSec) / 60;
    const int localMinutes = (utcMinutes + offsetHours * 60 + 1440) % 1440;
    return {localMinutes / 60, localMinutes % 60,
            phaseFromDot(sunDot(lonDeg, latDeg, sun)), true};
}

inline LocalClock localClockAt(int64_t utcEpochSec, float lonDeg, float latDeg) {
    return localClockAt(utcEpochSec, lonDeg, latDeg, subsolarPoint(utcEpochSec));
}

inline const char* phaseTag(DayPhase phase) {
    switch (phase) {
        case DayPhase::Day: return "DAY";
        case DayPhase::Twilight: return "DUSK";
        default: return "NIGHT";
    }
}

}
