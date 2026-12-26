// The switch units' settings: which channel sounds the fault alarm, and which outputs each unit checks.
#pragma once
#include "rules.h"

void unit_settings_begin();   // read what's saved
void check_unit_settings();   // twice a second: puts right any unit that differs
void on_screen_alarm(uint8_t unit, uint8_t ch, uint16_t count);        // from the other screen
void on_screen_sensing(uint8_t unit, uint8_t mask, uint16_t count);
