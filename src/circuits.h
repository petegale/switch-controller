#pragma once
#include <stdint.h>

// Factory default layout, used until a layout is saved from the setup page
// (gear, then "Set up from phone"). After that the saved layout is used instead.

static const char *DEFAULT_TITLE = "KELPIE";

struct DefaultCircuit {
    const char *name;
    bool bulb;         // a light: shown with a bulb, in the block of lights
    uint8_t unit;      // switch unit ID (NMEA 2000 bank instance)
    uint8_t channel;   // 1-8
};

static const DefaultCircuit DEFAULT_CIRCUITS[] = {
    { "Nav",         true,  1, 1 },
    { "Tri",         true,  1, 2 },
    { "Stern",       true,  1, 3 },
    { "Anchor",      true,  1, 4 },
    { "Deck",        true,  1, 5 },
    { "Steam",       true,  1, 6 },
    { "Cabin 1",     true,  1, 7 },
    { "Cabin 2",     true,  1, 8 },
    { "Engine",      true,  2, 1 },
    { "VHF",         false, 2, 2 },
    { "Instruments", false, 2, 3 },
    { "Autopilot",   false, 2, 4 },
    { "Fridge",      false, 2, 5 },
    { "Water",       false, 2, 6 },
    { "Sockets",     false, 2, 7 },
    { "Spare",       false, 2, 8 },
};
