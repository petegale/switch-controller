#pragma once
#include <stdint.h>

// The 16 circuits, in your order. Board and channel are the Waveshare relay (1-based).
// "💡 " at the start of a name shows as a lightbulb (the fonts only have 💡, no other emoji).

enum Group { LIGHTS, NAV, DOMESTIC };
static const char *GROUP_NAMES[] = { "LIGHTS", "NAV", "DOMESTIC" };

struct Circuit {
    const char *name;
    uint8_t board;
    uint8_t channel;
    Group group;
};

static const Circuit CIRCUITS[] = {
    { "💡 Nav",      1, 1, LIGHTS },
    { "💡 Tri",      1, 2, LIGHTS },
    { "💡 Stern",    1, 3, LIGHTS },
    { "💡 Anchor",   1, 4, LIGHTS },
    { "💡 Deck",     1, 5, LIGHTS },
    { "💡 Steam",    1, 6, LIGHTS },
    { "💡 Cabin 1",  1, 7, LIGHTS },
    { "💡 Cabin 2",  1, 8, LIGHTS },
    { "💡 Engine",   2, 1, LIGHTS },
    { "VHF",         2, 2, NAV },
    { "Instruments", 2, 3, NAV },
    { "Autopilot",   2, 4, NAV },
    { "Fridge",      2, 5, DOMESTIC },
    { "Water",       2, 6, DOMESTIC },
    { "Sockets",     2, 7, DOMESTIC },
    { "Spare",       2, 8, DOMESTIC },
};

#define NUM_CIRCUITS (int)(sizeof(CIRCUITS) / sizeof(CIRCUITS[0]))
