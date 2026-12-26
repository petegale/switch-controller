
#include "host.h"
EXP void sc_tap(int i, bool on) { on_switch(i, on); }
EXP int sc_state(int i) { return shown_state(i); }
EXP const char *sc_name(int i) { return cfg.c[i].name; }
EXP int sc_n() { return cfg.n; }
EXP bool sc_apply(const char *j) {
    char e[128] = "";
    bool old;
    bool ok = panel_apply_config(String(j), config_rev(), old, e, 128);
    if (!ok) host_log(DEV, e);
    return ok;
}
EXP void sc_reset(int i) { fault_reset(i); }
EXP void sc_json(char *b, int n) {
    String s;
    panel_state_json(s);
    snprintf(b, n, "%s", s.c_str());
}
EXP void sc_pos(double a, double o) {
    tN2kMsg m;
    SetN2kPGN129025(m, a, o);
    on_position(m);
}
EXP void sc_detail(int i, char *b, int n) {
    CircuitDetail d;
    circuit_detail(i, d);
    snprintf(b, n, "%s | %s", d.state, d.text);
}
EXP bool sc_keep(int i) { bool can = sun_can_keep(i); sun_keep(i); return can; }
EXP void sc_auto(bool on) { panel_set_auto_night(on); }
EXP uint32_t sc_goes_off(int i) { return sun_goes_off(i); }
EXP void sc_dismiss() { on_alerts_dismissed(); }
EXP int sc_lowsoc() { return BMV_ALARM_LOW_SOC; }
EXP int sc_lowv() { return BMV_ALARM_LOW_V; }
EXP void sc_cmd(const char *c) { run_command(c, true); }
// Saving from a page that was read when the layout had this number: 1 saved, 0 refused, 2 refused as out of date
EXP uint32_t sc_rev() { return config_rev(); }
EXP int sc_apply_rev(const char *j, uint32_t rev) {
    char e[128] = "";
    bool old = false;
    bool ok = panel_apply_config(String(j), rev, old, e, 128);
    return ok ? 1 : old ? 2 : 0;
}
// The command most chart plotters send: PGN 126208 for 127501. ch from 1.
EXP void sc_plotter(int dest, int bank, int ch, bool on) {
    tN2kMsg m;
    m.SetPGN(126208L);
    m.Priority = 3;
    m.Destination = dest;
    m.AddByte(1);
    m.Add3ByteInt(127501);
    m.AddByte(0xF8);
    m.AddByte(2);
    m.AddByte(1);
    m.AddByte(bank);
    m.AddByte(ch + 1);
    m.AddByte(on);
    NMEA2000.SendMsg(m);
}
// From the setup page: try a channel for 3 seconds, and which channels a unit senses (bit 0 = channel 1)
EXP bool sc_test(int unit, int ch) {
    char e[128] = "";
    bool ok = panel_test_channel(unit, ch, e, 128);
    if (!ok) host_log(DEV, e);
    return ok;
}
EXP bool sc_alarm(int unit, int ch) {
    char e[128] = "";
    bool ok = panel_set_alarm(unit, ch, e, 128);
    if (!ok) host_log(DEV, e);
    return ok;
}
EXP bool sc_sense(int unit, int mask) {
    char e[128] = "";
    bool ok = panel_set_sensing(unit, mask, e, 128);
    if (!ok) host_log(DEV, e);
    return ok;
}
