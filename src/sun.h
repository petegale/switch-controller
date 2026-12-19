#pragma once
#include <stdint.h>

// Sunrise and sunset for a UTC day (days since 1970) at a position, as UTC seconds.
// The sun's upper edge on the horizon, allowing for the air bending the light; within a
// minute or two of published times. False if the sun doesn't rise or set that day.
bool sun_rise_set(uint32_t day, float lat, float lon, uint32_t &rise, uint32_t &set);
