#pragma once
#include <stdint.h>

// Factory default layout, used until a layout is saved from the setup page
// (gear, then "Set up circuits"). After that the saved layout is used instead.

static const char *DEFAULT_TITLE = "KELPIE";
static const char *DEFAULT_GROUPS[] = { "Lights", "Nav", "Domestic" };

struct DefaultCircuit {
    const char *name;
    bool bulb;         // show a lightbulb
    uint8_t unit;      // switch unit ID (NMEA 2000 bank instance)
    uint8_t channel;   // 1-8
    uint8_t group;     // index into DEFAULT_GROUPS
};

static const DefaultCircuit DEFAULT_CIRCUITS[] = {
    { "Nav",         true,  1, 1, 0 },
    { "Tri",         true,  1, 2, 0 },
    { "Stern",       true,  1, 3, 0 },
    { "Anchor",      true,  1, 4, 0 },
    { "Deck",        true,  1, 5, 0 },
    { "Steam",       true,  1, 6, 0 },
    { "Cabin 1",     true,  1, 7, 0 },
    { "Cabin 2",     true,  1, 8, 0 },
    { "Engine",      true,  2, 1, 0 },
    { "VHF",         false, 2, 2, 1 },
    { "Instruments", false, 2, 3, 1 },
    { "Autopilot",   false, 2, 4, 1 },
    { "Fridge",      false, 2, 5, 2 },
    { "Water",       false, 2, 6, 2 },
    { "Sockets",     false, 2, 7, 2 },
    { "Spare",       false, 2, 8, 2 },
};
