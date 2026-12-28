#pragma once
#include <stdint.h>

// Settings message between this screen and the switch units. The same layout is
// in the switch unit's include/config.h; keep the two in step.
//
// PGN 61184 (proprietary, single frame). Bytes:
//   0-1  0x9FFE: manufacturer 2046 (none registered), industry 4 (marine)
//   2    type: 2 = request settings, 0x81 = settings report
//   3    switch unit ID (bank instance)
//   4    report only: channels sensed, bit 0 = channel 1. Always 0xFF from unit firmware after 0.5.0
//   5    report only: bit 0 = sense-off jumper fitted
//   6-7  report only: the fault alarm's switch unit ID and channel. Channel 9 is the unit's own buzzer
// Type 3 = set the fault alarm: 4 = its switch unit ID, 5 = its channel.
// Type 4 = the same from one screen to the others, with 6-7 = how many times it's been changed.
// Types 1 and 5 were for turning sensing off, up to unit firmware 0.5.0 and screen firmware 0.6.1.
// A unit sends a report to everyone at start-up, when its settings change and
// when asked.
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
enum { GET_SETTINGS = 2, SET_ALARM = 3, SCREEN_ALARM = 4, SETTINGS_REPORT = 0x81, FAULT_REPORT = 0x82 };
enum { FR_NONE = 0, FR_BLEW = 1, FR_NO_OUTPUT = 2, FR_NO_SUPPLY = 3, FR_BYPASS = 4, FR_RELAY_BOARD = 5 };
