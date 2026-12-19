#include "sun.h"
#include <math.h>

// The US Naval Observatory's "Almanac for Computers" method
static const double RAD = M_PI / 180.0;

static double norm(double v, double range) { v = fmod(v, range); return v < 0 ? v + range : v; }

// Hours UTC of sunrise or sunset on day-of-year n; false if it doesn't happen
static bool event(int n, double lat, double lon, bool rising, double &ut) {
    double lngHour = lon / 15.0;
    double t = n + ((rising ? 6.0 : 18.0) - lngHour) / 24.0;
    double M = 0.9856 * t - 3.289;                                     // the sun's mean anomaly
    double L = norm(M + 1.916 * sin(M * RAD) + 0.020 * sin(2 * M * RAD) + 282.634, 360);
    double RA = norm(atan(0.91764 * tan(L * RAD)) / RAD, 360);         // right ascension
    RA += floor(L / 90) * 90 - floor(RA / 90) * 90;                    // same quadrant as L
    RA /= 15.0;
    double sinDec = 0.39782 * sin(L * RAD), cosDec = cos(asin(sinDec));
    double cosH = (cos(90.833 * RAD) - sinDec * sin(lat * RAD)) / (cosDec * cos(lat * RAD));
    if (cosH > 1 || cosH < -1) return false;                           // polar day or night
    double H = (rising ? 360 - acos(cosH) / RAD : acos(cosH) / RAD) / 15.0;
    ut = H + RA - 0.06571 * t - 6.622 - lngHour;
    return true;
}

bool sun_rise_set(uint32_t day, float lat, float lon, uint32_t &rise, uint32_t &set) {
    // Day of the year (1 = 1 January)
    int32_t z = (int32_t)day + 719468, era = z / 146097;
    uint32_t doe = z - era * 146097;
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    uint32_t doyMar = doe - (365 * yoe + yoe / 4 - yoe / 100);        // from 1 March
    int y = yoe + era * 400 + (doyMar >= 306);
    bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    int n = doyMar >= 306 ? doyMar - 305 : doyMar + 60 + leap;

    double r, s;
    if (!event(n, lat, lon, true, r) || !event(n, lat, lon, false, s)) return false;
    // Sunrise in the 12 hours before local noon, sunset in the 12 after
    double noon = 12.0 - lon / 15.0;
    while (r > noon) r -= 24;
    while (r < noon - 12) r += 24;
    while (s < noon) s += 24;
    while (s > noon + 12) s -= 24;
    rise = (uint32_t)((int64_t)day * 86400 + (int64_t)lround(r * 3600));
    set = (uint32_t)((int64_t)day * 86400 + (int64_t)lround(s * 3600));
    return true;
}
