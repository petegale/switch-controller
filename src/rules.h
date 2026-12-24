#pragma once
#include "units.h"

// Switching circuits, and checking that they switched: taps, rules, timers and the setup page's
// test. Rules run here, on what the units report, so they apply however a circuit was switched,
// as long as this screen is on.

enum Why : uint8_t { BY_TAP, BY_RULE, BY_TIMER, BY_SUN, BY_TEST };   // who wants a circuit switched
bool want_switch(uint8_t unit, uint8_t ch, bool on, Why why);   // sends it, and again if the unit doesn't report it
bool is_pending(uint8_t unit, uint8_t ch);   // still trying
void check_pending();                        // call often

void apply_rules(int circuit, bool on);      // a circuit has just come on (or shows a fault) or gone off
void rules_when_live(int circuit, uint32_t since);   // it came on, and really has power
void check_timers();                         // call twice a second

bool under_test(uint8_t unit, uint8_t ch);
void test_over();                            // the unit says it's off again
void check_test();                           // call twice a second

// Rules, timers and sunrise switch-offs that didn't work, for the alert. Each is forgotten
// once the circuit is as the rule wanted, or someone taps it.
struct Failed { bool used; Why why; uint8_t unit, ch; bool on; };
static const int MAX_FAILED = 8;
extern Failed failed[MAX_FAILED];
void check_failed();
