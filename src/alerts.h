#pragma once
#include "units.h"

// The alert list behind the warning triangle, and the clock battery check.

void update_alert();
void check_clock_battery();              // call once at start-up
extern bool clockBattBad;
extern bool testMode;                    // in main.cpp: made-up battery, tanks and history
