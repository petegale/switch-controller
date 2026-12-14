# Kelpie switch panel (prototype)

Touchscreen switch panel for two Waveshare boards:
- **ESP32-S3-Touch-LCD-5B**: 1024 x 600 (default)
- **ESP32-S3-Touch-LCD-4.3B**: 800 x 480

16 switches, one for each relay on two 8-channel Waveshare relay boards.
Landscape layout: lights as 3 x 3 bulb tiles on the left, nav above domestic on the right.
The backlight turns off after 10 minutes without a touch (`SCREEN_SLEEP_MS` in `src/main.cpp`). The next touch only wakes the screen, so nothing is switched by accident.
The gear icon in the header opens settings: brightness and night mode, both saved across restarts.
Neither board can dim its backlight, so brightness is a dark overlay drawn over the screen.
Tap to toggle. Each tap goes out on NMEA 2000 (CAN on GPIO15/16) as PGN 127502 to the relay board whose unit ID matches the circuit's board number.
The switches then follow what the relay boards report in PGN 127501, so they show the real state.

## Build and flash
Open the folder in VS Code with the pioarduino extension.
Pick the environment for your screen in the PlatformIO toolbar, then Build and Upload:
- `lcd_5b` for the 5" (1024 x 600). This is the default.
- `lcd_43b` for the 4.3" (800 x 480).

The serial monitor runs at 115200.

## Changing circuit names
Edit `src/circuits.h`: name, relay board, channel and group (LIGHTS, NAV or DOMESTIC) for each circuit.
"💡 " at the start of a name shows as a lightbulb.

## Spacing and sizes
Margins, gaps and column widths are set at the top of `src/ui.cpp`, in pixels for the 800 x 480 screen.
They're scaled automatically from the screen height, so the 5B gets the same layout at 1.25x.
Font sizes for each screen are in `FONTS_SMALL` and `FONTS_LARGE` in the same file.

## Files
- `src/circuits.h`: circuit names
- `src/ui.cpp`: the switch screen
- `src/panel_font_*.c`: Montserrat with the lightbulb added, sizes 24, 28 and 36 (4.3B) and 30, 36 and 44 (5B)
- `src/board.cpp`: screen, touch and backlight set-up. Both boards share pins; only the screen size and timings differ.
- `src/main.cpp`: NMEA 2000 commands out and relay status in
- `src/n2k_twai.cpp`: the CAN driver, shared with the relay board firmware
