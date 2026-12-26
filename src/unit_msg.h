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
//   5    report only: bit 0 = sense-off jumper fitted, bits 1-7 = the fault alarm's change count
//   6-7  report only: the fault alarm's switch unit ID and channel. Channel 9 is the unit's own buzzer
// Type 3 = set the fault alarm: 4 = its switch unit ID, 5 = its channel.
// A unit sends a report to everyone at start-up, when its settings change,
// when asked and every 10 s.
// The units agree on the fault alarm by its change count: each takes the newest it hears.
// It goes 1 to 127, then back to 1. 0 = never set.
//
// Fault report (type 0x82), sent by a unit when any channel's fault reason changes
// and every 2 s while any channel has one:
//   3    switch unit ID
//   4-7  reason per channel, 4 bits each: byte 4 low nibble = channel 1, high = 2, ...
// Reasons: 0 none, 1 blew while on (was live, went dead), 2 no output (never went
// live), 3 no supply (several went dead at once), 4 bypass (off but live),
// 5 relay board not answering.
static const uint32_t PGN_SETTINGS = 61184;
static const uint16_t SETTINGS_PREFIX = 0x9FFE;
enum { SET_SENSING = 1, GET_SETTINGS = 2, SET_ALARM = 3, SETTINGS_REPORT = 0x81, FAULT_REPORT = 0x82 };
enum { FR_NONE = 0, FR_BLEW = 1, FR_NO_OUTPUT = 2, FR_NO_SUPPLY = 3, FR_BYPASS = 4, FR_RELAY_BOARD = 5 };
