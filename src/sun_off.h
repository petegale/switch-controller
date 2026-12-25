#pragma once
#include "units.h"

// Turning circuits off 30 minutes after sunrise, and the boat's position, which that needs.

void sun_begin();                        // load what was saved; call once
void sun_heard(const Unit *u);           // a unit has reported what's on
void check_sun_off();                    // call twice a second
const char *sun_blocked();               // why it can't work now (no time or position), or nullptr
bool sun_last_turn(uint32_t &at, bool &dark);   // when it last got dark or the sun last rose; false if not known
void sun_report();                       // print it all to the console

void on_position(const tN2kMsg &msg);
void save_position(double lat, double lon, const char *from);
