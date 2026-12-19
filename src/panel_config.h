#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

// The panel layout: title, up to 4 named groups, and the circuits shown in them,
// each with its rules. Saved as JSON in flash (/panel.json) and edited from the
// setup web page. Circuit order in the list is the order within each group.

static const int MAX_GROUPS = 4;
static const int MAX_CIRCUITS = 32;
static const int MAX_LINKS = 8;
static const int NAME_LEN = 24;

// A circuit reference: switch unit ID and channel, packed as unit << 8 | channel.
// Written "unit.channel" in JSON, e.g. "1.4".
typedef uint16_t CircuitRef;
inline CircuitRef make_ref(uint8_t unit, uint8_t ch) { return (CircuitRef)(unit << 8 | ch); }
inline uint8_t ref_unit(CircuitRef r) { return r >> 8; }
inline uint8_t ref_ch(CircuitRef r) { return r & 0xFF; }

struct CircuitCfg {
    char name[NAME_LEN];
    bool bulb;
    uint8_t unit, ch, group;
    // Rules
    uint16_t timer_min;          // switch off after this many minutes on (0 = never)
    bool confirm;                // ask before switching from the screen
    bool sun_timer;              // a sunset-to-sunrise timer on its detail card (the anchor light)
    uint8_t n_off, n_with;
    CircuitRef off[MAX_LINKS];   // switched off when this comes on
    CircuitRef with[MAX_LINKS];  // follow this one, on and off
};

struct PanelCfg {
    char title[NAME_LEN];
    uint8_t n_groups;
    char groups[MAX_GROUPS][NAME_LEN];
    uint8_t n;
    CircuitCfg c[MAX_CIRCUITS];
};

extern PanelCfg cfg;

void config_load();   // from flash (or its backup), or the defaults in circuits.h
extern bool cfg_lost; // a saved layout existed but couldn't be read: the defaults are showing
bool config_save();
// Parse and check a layout. On failure, err says what's wrong and out is unchanged.
bool config_from_json(const char *json, size_t len, PanelCfg &out, char *err, size_t errlen);
void config_to_json(const PanelCfg &c, JsonObject obj);
int config_find(uint8_t unit, uint8_t ch);   // circuit index, or -1
