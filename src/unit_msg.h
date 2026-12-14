#pragma once
#include <stdint.h>

// Settings message between this screen and the switch units. The same layout is
// in the switch unit's include/config.h; keep the two in step.
//
// PGN 61184 (proprietary, single frame). Bytes:
//   0-1  0x9FFE: manufacturer 2046 (none registered), industry 4 (marine)
//   2    type: 1 = set sensing, 2 = request settings, 0x81 = settings report
//   3    switch unit ID (bank instance)
//   4    sensing, bit 0 = channel 1 (set and report)
//   5    report only: bit 0 = sense-off jumper fitted
// A unit sends a report to everyone at start-up, when its settings change and
// when asked.
static const uint32_t PGN_SETTINGS = 61184;
static const uint16_t SETTINGS_PREFIX = 0x9FFE;
enum { SET_SENSING = 1, GET_SETTINGS = 2, SETTINGS_REPORT = 0x81 };
