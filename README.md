# NMEA 2000 switch controller

Touchscreen switch panel for two Waveshare boards:
- **ESP32-S3-Touch-LCD-5B**: 1024 x 600 (default)
- **ESP32-S3-Touch-LCD-4.3B**: 800 x 480

It controls NMEA 2000 switch units, such as the [Waveshare 8-relay switch unit](https://github.com/petegale/switch-bank-waveshare).
Tap to toggle. Each tap goes out on NMEA 2000 (CAN on GPIO15/16) as PGN 127502 to the switch unit whose ID matches the circuit's unit.
The switches then follow what the units report in PGN 127501, so they show the real state.

## Download and flash
Firmware, ready to flash (version 0.3.0). Pick the file for your screen:
- [switch-panel-4.3b.bin](https://github.com/petegale/switch-controller/releases/latest/download/switch-panel-4.3b.bin) for the ESP32-S3-Touch-LCD-4.3B
- [switch-panel-5b.bin](https://github.com/petegale/switch-controller/releases/latest/download/switch-panel-5b.bin) for the ESP32-S3-Touch-LCD-5B

All versions are on the [releases page](https://github.com/petegale/switch-controller/releases).
Each switch unit needs its own firmware too: see the [switch unit](https://github.com/petegale/switch-bank-waveshare#download-and-flash).

No software to install: use Chrome or Edge on a computer.
1. Download the file for your board (above).
2. Plug the board into the computer with a USB-C cable.
3. Open the [ESP flasher](https://espressif.github.io/esptool-js/), click **Connect** and pick the board's port. It's usually called "USB JTAG/serial debug unit".
4. Set **Flash Address** to `0x0`, choose the downloaded file and click **Program**. It takes a minute or two.
5. When it finishes, press the board's RESET button, or unplug it and plug it back in.

If Connect doesn't find the board, hold BOOT, press and release RESET, let go of BOOT and try again.

Flashing keeps the circuit layout. It resets brightness, night mode and the Wi-Fi password (a new one is shown on the setup screen).

## What a switch shows
| Switch | Meaning | Tap |
|---|---|---|
| Green | On | switches off |
| Dark | Off | switches on |
| Red, with ⚠ FAULT | switched on, but the output isn't live: fuse blown, no supply or relay failed | switches off |
| Dark with a red outline, ⚠ FAULT | off now, but it faulted when last on | switches on |
| Dark with a red outline, no words | its switch unit hasn't been heard for 10 seconds, or two units have its ID: see the alert in the header | does nothing |
| Dark with a red outline, MISSING | its switch unit doesn't have that channel | does nothing |

For the first 10 seconds after start-up, switches show Off while the units are heard for the first time.
After a tap, the switch shows the new state for 1.5 seconds while the unit catches up.

Press and hold a switch for its card: its state, any fault and what to check.

A circuit can be set up to turn off 30 minutes after sunrise (for an anchor light). Turn it on by hand. While it's on, a tag shows when it goes off, such as **OFF 08:02**. To leave it on, untick **Turn off 30 mins after sunrise** on its card. It needs the time and position from the chartplotter once, then works with the instruments off. If the time or position isn't known, or the clock's coin cell is flat or missing, there's an alert. The clock chip can't tell when the cell is only getting low.

To clear a fault, press and hold the switch and tap **Reset fault**. If the circuit is still on, the button is **Switch off**, which clears the fault too.
The mark also clears by itself when the circuit next comes on properly. If the cause isn't fixed, the fault comes back when you switch it on.

## Settings
A new alert shows in words in the header for 10 seconds, then as a triangle. Tap it for the list. Red alerts need you now: a lost layout, units with no signal or the same ID, and battery alarms. Orange ones leave everything working: no time or position for a sunrise switch-off, a flat clock battery and test data showing. The number beside the triangle counts the alerts you haven't dismissed. **Dismiss all** leaves just the triangle, in the same colour as the rest of the header. Each alert goes when its problem is fixed, and comes back if it happens again or the screen restarts.

The time is at the right of the header, or `--:--` until it's known. The gear icon in the header opens settings: brightness, night mode and **Set up from phone**.
Brightness and night mode are saved across restarts.
Neither board can dim its backlight, so brightness is a dark overlay drawn over the screen.
The backlight turns off after 10 minutes without a touch (`SCREEN_SLEEP_MS` in `src/main.cpp`). The next touch only wakes the screen, so nothing is switched by accident.

## Setting up circuits
Everything about the circuits is set from a phone, with no laptop or reflashing:
1. Tap the gear, then **Set up from phone**. The screen turns its Wi-Fi on and shows two QR codes.
2. Scan the first to join the screen's Wi-Fi network ("Switch panel" and 4 characters). The password is shown under it.
3. Scan the second to open the setup page. Its address is shown under it, and ends in 8 random characters that only this screen knows. They keep others on the same Wi-Fi out without a login, and never change, so you can bookmark the page.
4. Once the page has loaded, the screen says to keep its panel open instead of showing the codes. **Show QR codes** brings them back, for another phone.
5. Make the changes. They're saved when you leave each page.
6. When you've finished, tap the **X** on the screen. Wi-Fi turns off again. It also turns itself off after 15 minutes without the page being used.

The setup page lists the circuits as the screen shows them: lights, then everything else, with arrows to change the order. Tap a circuit to change it:
- **Name** and whether it's a light. Lights get a lightbulb and are kept together.
- **Test** turns it on for 3 seconds without running its rules, to check what's wired to it. It's off for circuits that ask before switching.
- **Check for faults:** whether the unit reads the channel's output back. Untick it for a channel with no sense wire, so it doesn't show as a fault. This is saved on the switch unit itself. It needs the switch unit firmware with saved sensing (PGN 61184); with older firmware it isn't shown.
- **Rules**, below. They're listed on every circuit they involve.
- **Remove from the screen.**

**Add a circuit** lists the channels not in use. **Battery monitor**, **Your Wi-Fi** and **More** (title, test data and backup) are below that. A backup is useful when replacing a screen.

The screen lays the switches out by itself: lights in one block with the bulb above the name, everything else in another. With too many circuits for every name to fit, long names are shortened with "...".

The layout is saved in the screen's flash (`/panel.json`). Until one is saved, the screen uses the defaults in `src/circuits.h`. If a saved layout is ever lost, the switches show unit and channel numbers ("Unit 1.4") with a warning, until you load a backup.

## Rules
Each circuit can have:
- **Switch these off when it comes on:** an interlock, such as Anchor off when Nav comes on.
- **These follow it, on and off:** linked circuits.
- **Switch off after a number of minutes.**
- **Ask before switching from the screen:** a Yes/Cancel question before a tap takes effect.

Rules act on what the switch units report, so they work however a circuit was switched: from this screen, a chart plotter or a unit's console. They run on this screen, so they stop if it's off or fails. Switching itself still works without it. Anything safety-critical belongs in the switch unit firmware instead.

## Build from source
Open the folder in VS Code with the pioarduino extension.
Pick the environment for your screen in the PlatformIO toolbar, then Build and Upload:
- `lcd_5b` for the 5" (1024 x 600). This is the default.
- `lcd_43b` for the 4.3" (800 x 480).

The serial monitor runs at 115200. It logs switching, faults, rules, units found and Wi-Fi.

## Spacing and sizes
Margins and gaps are set at the top of `src/ui.cpp`, in pixels for the 800 x 480 screen.
They're scaled automatically from the screen height, so the 5B gets the same layout at 1.25x.
Font sizes for each screen are in `FONTS_SMALL` and `FONTS_LARGE` in the same file.
The fonts only have plain letters, numbers and punctuation (and the lightbulb), so other characters in names show as `?`.

## Files
- `src/main.cpp`: NMEA 2000, the switch units heard, switch states, rules and timers
- `src/ui.cpp`: the switch screen, automatic layout, settings and the setup panel
- `src/panel_config.cpp`: the saved layout (JSON in flash) and its checks
- `src/circuits.h`: the default layout
- `src/overlay.cpp`: opens and closes the pop-up panels quickly, without drawing the page behind them again
- `src/web.cpp` and `src/web_page.h`: the Wi-Fi access point and the setup page
- `src/unit_msg.h`: the settings message shared with the switch units (PGN 61184)
- `src/panel_font_*.c`: Montserrat Medium, and SemiBold (`bold`) for switch names and tags
- `src/waves.cpp`: the faint wave lines behind the pages
- `src/board.cpp`: screen, touch and backlight set-up. Both boards share pins; only the screen size and timings differ.
- `src/n2k_twai.cpp`: the CAN driver, shared with the switch unit firmware

## Not tested yet
- The setup page has been tested in a browser against a stand-in for the screen, not on the screen itself.
- Setting sensing from the setup page hasn't been tried with a real switch unit. The relay board needs reflashing with the current switch unit firmware first.
- Wi-Fi on these screens can disturb the display; it has a bounce buffer for this, but check for flicker while the setup panel is open.
