#include <Arduino.h>
#include <Preferences.h>
#include <lvgl.h>
#include <N2kMessages.h>
#include "board.h"
#include "ui.h"
#include "circuits.h"
#include "n2k_twai.h"

// NMEA 2000: taps go out as PGN 127502 (Switch Bank Control) to the relay board
// whose bank instance matches the circuit's board number. The switches show what
// the relay boards report in PGN 127501, not what was tapped.

static const int PIN_CAN_TX = 15;   // 4.3B and 5B
static const int PIN_CAN_RX = 16;

// After a tap, ignore status for that circuit this long, so a status message
// sent before the relay switched doesn't flick the button back.
static const uint32_t TAP_HOLD_MS = 1500;

// Backlight off after this long with no touch; the next touch wakes it.
static const uint32_t SCREEN_SLEEP_MS = 10UL * 60 * 1000;

static tNMEA2000_twai NMEA2000(PIN_CAN_TX, PIN_CAN_RX);
static Preferences prefs;   // brightness, night mode and N2K address, kept across restarts

static const unsigned long TransmitMessages[] = { 127502L, 0 };
static const unsigned long ReceiveMessages[]  = { 127501L, 0 };

static uint32_t tappedAt[NUM_CIRCUITS];

void on_switch(int circuit, bool on) {
    const Circuit &c = CIRCUITS[circuit];
    tN2kBinaryStatus cmd;
    N2kResetBinaryStatus(cmd);   // every channel "unavailable" = leave alone
    N2kSetStatusBinaryOnStatus(cmd, on ? N2kOnOff_On : N2kOnOff_Off, c.channel);
    tN2kMsg msg;
    SetN2kPGN127502(msg, c.board, cmd);
    bool sent = NMEA2000.SendMsg(msg);
    tappedAt[circuit] = millis() | 1;
    Serial.printf("Board %u relay %u (%s): %s%s\n", c.board, c.channel, c.name, on ? "ON" : "OFF",
                  sent ? "" : "  [not sent, CAN down]");
}

static void onMessage(const tN2kMsg &msg) {
    if (msg.PGN != 127501L) return;
    unsigned char instance;
    tN2kBinaryStatus status;
    if (!ParseN2kPGN127501(msg, instance, status)) return;

    static uint32_t seen = 0;   // log each board the first time it's heard
    if (instance < 32 && !(seen & (1u << instance))) {
        seen |= 1u << instance;
        Serial.printf("Relay board %u found at N2K address %u\n", instance, msg.Source);
    }

    static uint32_t faultLogged = 0;
    for (int i = 0; i < NUM_CIRCUITS; i++) {
        const Circuit &c = CIRCUITS[i];
        if (c.board != instance) continue;
        if (tappedAt[i] && millis() - tappedAt[i] < TAP_HOLD_MS) continue;
        tappedAt[i] = 0;
        tN2kOnOff v = N2kGetStatusOnBinaryStatus(status, c.channel);
        if (v == N2kOnOff_Unavailable) continue;
        if (v == N2kOnOff_Error) {
            if (!(faultLogged & (1u << i))) Serial.printf("%s: FAULT reported by relay board\n", c.name);
            faultLogged |= 1u << i;
        } else {
            faultLogged &= ~(1u << i);
        }
        ui_set_state(i, v == N2kOnOff_On);
    }
}

void on_settings_changed(int brightness, bool night) {
    prefs.putInt("brightness", brightness);
    prefs.putBool("night", night);
    Serial.printf("Settings saved: brightness %d%%, night mode %s\n", brightness, night ? "on" : "off");
}

static void n2k_begin() {
    uint32_t unique = (uint32_t)(ESP.getEfuseMac() & 0x1FFFFF);
    char serial[16];
    snprintf(serial, sizeof(serial), "%06lX", (unsigned long)unique);

    NMEA2000.SetN2kCANSendFrameBufSize(150);
    NMEA2000.SetN2kCANReceiveFrameBufSize(150);
    NMEA2000.SetProductInformation(serial, 1002, "Switch Panel", "0.1.0", "ESP32-S3-Touch-LCD", 1);
    // Class 120 Display, function 130 Display; 2046 = no registered manufacturer
    NMEA2000.SetDeviceInformation(unique, 130, 120, 2046);
    NMEA2000.SetMode(tNMEA2000::N2km_ListenAndNode, prefs.getUChar("addr", 30));
    NMEA2000.EnableForward(false);
    NMEA2000.ExtendTransmitMessages(TransmitMessages);
    NMEA2000.ExtendReceiveMessages(ReceiveMessages);
    NMEA2000.SetMsgHandler(onMessage);
    if (!NMEA2000.Open()) Serial.println("NMEA 2000 open failed");
}

void setup() {
    Serial.begin(115200);
    prefs.begin("panel", false);
    board_init();
    ui_create(prefs.getInt("brightness", 100), prefs.getBool("night", false));
    n2k_begin();
    Serial.println("Kelpie switch panel ready");
}

void loop() {
    NMEA2000.ParseMessages();
    NMEA2000.checkBus();
    if (NMEA2000.ReadResetAddressChanged()) {
        prefs.putUChar("addr", NMEA2000.GetN2kSource());
        Serial.printf("N2K address now %u\n", NMEA2000.GetN2kSource());
    }
    board_check_sleep(SCREEN_SLEEP_MS);
    lv_timer_handler();
    delay(5);
}
