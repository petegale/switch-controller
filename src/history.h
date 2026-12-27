#pragma once
#include <stdint.h>

// History for the battery and tank charts, in the same shape as the sensor hub's:
// hourly means for 31 days and daily means for 400 days, plus the hour and day in
// progress. Charts show 24 hourly, 30 daily or 12 monthly columns.
//
// The time comes from whichever arrives first: the chartplotter on NMEA 2000, an internet
// time server (on your Wi-Fi), or the phone or laptop opening the setup page. Until then,
// readings are kept by hours since power-on (up to 72 hours), and filed under their real
// hours once the time is known, so nothing is lost. Charts show "3 hours ago" meanwhile.
// Saved to flash once an hour, and the hour in progress every 5 minutes, so a restart loses at
// most 5 minutes.

enum HistMetric {
    HM_SOC, HM_VOLTS, HM_AMPS, HM_AUX,   // HM_AUX: the BMV's aux input (starter battery)
    HM_TANK0,                    // tanks take HM_TANK0 .. HM_TANK0 + HIST_TANKS - 1
    HIST_TANKS = 6,
    HIST_METRICS = HM_TANK0 + HIST_TANKS,
};
enum HistWindow { HW_24H, HW_30D, HW_1Y };

static const int16_t HIST_NO_DATA = INT16_MIN;   // a gap: not the same as zero

// Stored scale: value x HIST_SCALE[metric] as int16
extern const float HIST_SCALE[HIST_METRICS];

void hist_begin();                                // load the saved history
void hist_set_time(uint32_t epoch, const char *from);   // UTC seconds; from: "NMEA 2000" etc., for the log
void hist_bus_time(uint32_t epoch);                     // the same from the instruments: a big change must last a minute
uint32_t hist_now();                              // UTC seconds now, or 0 if not known
void hist_sample(int metric, float value);        // a current reading; call every few seconds
void hist_loop();                                 // hour and day rollover, saving

// Which tank a metric slot holds: slots are kept by (fluid type, instance), so a
// tank keeps its history across restarts. Returns -1 if all slots are taken.
int hist_tank_slot(uint8_t type, uint8_t instance);

// Columns for a chart, oldest first. offset = columns back from the newest.
// newest_start is the UTC start of the right-hand column, for labelling, or 0 when the
// time isn't known yet: then 24 hours shows hours since power-on, and the longer
// windows return false (nothing can be placed by date).
bool hist_series(int metric, HistWindow w, int offset, int16_t *out, int count, uint32_t &newest_start);
int hist_columns(HistWindow w);                   // 24, 30 or 12

// Test data: a separate made-up year of history that is shown instead of the real one
// and never saved (made afresh at each start).
void hist_demo(bool on);
bool hist_demo_on();

void days_to_ymd(uint32_t days, int &y, int &m, int &d);   // days since 1970-01-01
