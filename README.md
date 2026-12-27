# NMEA 2000 switch controller

[![Build and test](https://github.com/petegale/switch-controller/actions/workflows/check.yml/badge.svg)](https://github.com/petegale/switch-controller/actions/workflows/check.yml)

Touchscreen switch panel for two Waveshare boards:
- **ESP32-S3-Touch-LCD-5B**: 1024 x 600 (default)
- **ESP32-S3-Touch-LCD-4.3B**: 800 x 480

It controls NMEA 2000 switch units, such as the [Waveshare 8-relay switch unit](https://github.com/petegale/switch-bank-waveshare). It also shows a Victron battery monitor and the boat's tanks, with history charts.
Tap to toggle. Each tap goes out on NMEA 2000 (CAN on GPIO15/16) as PGN 127502 to the switch unit whose ID matches the circuit's unit.
The switches then follow what the units report in PGN 127501, so they show the real state.

![The switches: lights on the left with bulbs, everything else on the right, and circuits that are on in green](docs/switches.png)

| Battery | Tanks |
|---|---|
| ![Battery page: voltage, current, state of charge and starter battery](docs/battery.png) | ![Tank page: fresh water and fuel levels](docs/tanks.png) |

| Dark | Night |
|---|---|
| ![The switches in dark mode](docs/dark.png) | ![The switches in night mode, all in red](docs/night.png) |

These are drawn by the firmware's own code on a computer, at the 5" screen's size, with made-up readings.

## Download and flash
Firmware, ready to flash (version 0.6.1).

Pick the file for your screen:
- [switch-panel-4.3b.bin](https://github.com/petegale/switch-controller/releases/latest/download/switch-panel-4.3b.bin) for the ESP32-S3-Touch-LCD-4.3B
- [switch-panel-5b.bin](https://github.com/petegale/switch-controller/releases/latest/download/switch-panel-5b.bin) for the ESP32-S3-Touch-LCD-5B

All versions are on the [releases page](https://github.com/petegale/switch-controller/releases).
Each switch unit needs its own firmware too: see the [switch unit](https://github.com/petegale/switch-bank-waveshare#download-and-flash). Use 0.5.0 for the fault alarm. Older ones still switch, with rules and timers, but 0.3.0 doesn't say why a circuit has faulted or mark bypassed circuits, and shows short dips in the supply as faults.

No software to install: use Chrome or Edge on a computer.
1. Download the file for your board (above).
2. Turn off the board's 12 V supply, then plug it into the computer with a USB-C cable. The computer can't see it with the 12 V on.
3. Open the [ESP flasher](https://espressif.github.io/esptool-js/), click **Connect** and pick the board's port. It's usually called "USB JTAG/serial debug unit".
4. Set **Flash Address** to `0x0`, choose the downloaded file and click **Program**. It takes a minute or two.
5. When it finishes, press the board's RESET button, or unplug it and plug it back in.

If Connect doesn't find the board, hold BOOT, press and release RESET, let go of BOOT and try again.

Flashing this way keeps the circuit layout and the history. It resets everything else: brightness, light, dark or night mode, the battery monitor's key, your Wi-Fi, the setup page's address and both passwords (setup Wi-Fi and updates). Updating over Wi-Fi, or with Upload in PlatformIO, keeps the lot.

## What a switch shows
| Switch | Meaning | Tap |
|---|---|---|
| Green | On | switches off |
| Green, BYPASS | switched off, but still live: its bypass fuse is fitted, or the relay is stuck on | sends off, but the power stays on |
| Grey | Off | switches on |
| Red with stripes, ⚠ FAULT | switched on, but the output isn't live: fuse blown, no supply or relay failed | switches off |
| Grey with a red outline, ⚠ FAULT | off now, but it faulted when last on | switches on |
| Grey with a red outline, no words | its switch unit hasn't been heard for 10 seconds, or two units have its ID: see the alert in the header | does nothing |
| Grey with a red outline, MISSING | its switch unit doesn't have that channel | does nothing |

In dark mode, switches that are off are dark green. In night mode everything is red: on is bright and off is nearly black.

For the first 10 seconds after start-up, switches show Off while the units are heard for the first time.
After a tap, the switch shows the new state for 1.5 seconds while the unit catches up.

Press and hold a switch for its card: its state, any fault and what to check.

A circuit can be set up to turn off 30 minutes after sunrise (for an anchor light). Turn it on by hand. While it's on, a tag shows when it goes off, such as **OFF 08:02**. To leave it on past sunrise, press and hold it and tap **Leave it on**. That lasts until it's next switched off, then it's back to normal. It needs the time and position from the chartplotter once, then works with the instruments off. If the time or position isn't known, or the clock's coin cell is flat or missing, there's an alert. The clock chip can't tell when the cell is only getting low.

To clear a fault, press and hold the switch and tap **Reset fault**. If the circuit is still on, the button is **Switch off**, which clears the fault too.
The mark also clears by itself when the circuit next comes on properly. If the cause isn't fixed, the fault comes back when you switch it on.

### Fault alarm
An alarm sounds for 30 seconds when a circuit is on but has no power, such as when its fuse blows or was already blown when it was switched on. It doesn't matter what switched it on. Clearing the fault stops it sooner.

It starts as the switch unit's own buzzer. For something louder, wire a siren to a channel you aren't using and choose that channel under **More** on the setup page. It then sounds for faults on every switch unit. The switch units do all this themselves, so it works with this screen off. If the siren's unit isn't on the network, the others use their buzzers.

It needs switch unit firmware 0.5.0 or newer, and doesn't work for a channel with **Check for faults** unticked. Untick that for a channel with no sense wire, or it sets off the alarm whenever it's switched on.

## Battery and tanks
Swipe left or right to move between the switches, the battery and the tanks. It goes round in a circle, and returns to the switches after 2 minutes without a touch.

- **Battery:** voltage, current, state of charge, time left and the starter battery, from a Victron BMV-712. The screen listens to the monitor's Bluetooth broadcasts, so nothing is wired or paired. It needs the monitor's key once: on the setup page, **Battery monitor** says where to find it. That page also sets which figures show in the header. Tap them there to open the battery page.
- **Tanks:** up to 6, found by themselves from any tank sender on NMEA 2000 (PGN 127505).
- **History:** tap a figure or a tank for its chart: 24 hours, 30 days or a year. Press a bar for its value and time. History is saved once an hour, so a restart loses at most the last hour.

The time comes from the chartplotter, the internet (on your Wi-Fi) or the phone that opens the setup page, whichever is first. A CR927 coin cell keeps it through a power cut.

## Alerts
A new alert shows in words in the header for 10 seconds, then as a triangle. Tap it for the list. Red alerts need you now: a lost layout, units with no signal or the same ID, battery alarms, and a rule, timer or sunrise switch-off that didn't work. Orange ones leave everything working: no time or position for a sunrise switch-off, a flat clock battery (checked at start-up) and test data showing. The number beside the triangle counts the alerts you haven't dismissed. **Dismiss all** leaves just the triangle, in the same colour as the rest of the header. Each alert goes when its problem is fixed, and comes back if it happens again or the screen restarts.

## Settings
The time is at the right of the header, or `--:--` until it's known. The gear icon in the header opens settings:
- **Brightness**
- **Light**, **Dark** or **Night:** the screen's colours. It starts as Light. Night is all red, to keep your night vision. It comes on by itself half an hour after sunset, and at sunrise the screen goes back to Light or Dark, whichever you last chose. Tap another one to change it until the next sunset or sunrise. To stop it for good, untick it under **More** on the setup page. It needs the time and position from the chartplotter once, as the sunrise switch-off does.
- **Set up from phone**

Brightness and the colours are saved across restarts.
Neither board can dim its backlight, so brightness is a dark overlay drawn over the screen.
The backlight turns off after 10 minutes without a touch (`SCREEN_SLEEP_MS` in `src/main.cpp`). The next touch only wakes the screen, so nothing is switched by accident.

## Setting up circuits
Everything about the circuits is set from a phone, with no laptop or reflashing:
1. Tap the gear, then **Set up from phone**. The screen turns its Wi-Fi on and shows two QR codes.
2. Scan the first to join the screen's Wi-Fi network ("Switch panel" and 4 characters). The password is shown under it.
3. Scan the second to open the setup page. Its address is shown under it, and ends in 8 random characters that only this screen knows. They keep others on the same Wi-Fi out without a login, and never change, so you can bookmark the page.
4. Once the page has loaded, the screen says to keep its panel open instead of showing the codes. **Show QR codes** brings them back, for another phone.
5. Make the changes. They're saved when you leave each page. If the layout has been changed on another phone meanwhile, yours isn't saved: the page says so and shows the new one.
6. When you've finished, tap the **X** on the screen. Wi-Fi turns off again. It also turns itself off after 15 minutes without the page being used.

The page has the same colours as the screen: Light, Dark or Night.

The setup page lists the circuits as the screen shows them: lights, then everything else, with arrows to change the order. Tap a circuit to change it:
- **Name** and whether it's a light. Lights get a lightbulb and are kept together.
- **Test** turns it on for 3 seconds without running its rules, to check what's wired to it. It's off for circuits that ask before switching.
- **Check for faults:** whether the unit reads the channel's output back. Untick it for a channel with no sense wire, so it doesn't show as a fault or set off the fault alarm.
- **Rules**, below. They're listed on every circuit they involve.
- **Remove from the screen.**

**Add a circuit** lists the channels not in use, leaving out one chosen as the fault alarm. **Battery monitor**, **Your Wi-Fi** and **More** (title, night mode, fault alarm, test data and backup) are below that. A backup is useful when replacing a screen.

**Your Wi-Fi** joins the screen to your home or boat network, so the phone keeps its internet while you use the setup page. It's also how the screen gets updates and the time from the internet.

The screen lays the switches out by itself: lights in one block with the bulb above the name, everything else in another. With too many circuits for every name to fit, long names are shortened with "...".

The layout is saved in the screen's flash (`/panel.json`). Until one is saved, the screen uses the defaults in `src/circuits.h`. If a saved layout is ever lost, the switches show unit and channel numbers ("Unit 1.4") with a warning, until you load a backup.

### Adding or replacing a switch unit
Set its [ID jumpers](https://github.com/petegale/switch-bank-waveshare#setting-the-switch-unit-id) and connect it. A new unit needs an ID of its own. A replacement needs the same ID as the old one, and then works straight away.

The screen keeps the units' settings (**Check for faults** and the fault alarm) and gives them to each unit it hears, whatever that unit had before. Two screens share them, and a new screen takes them from the units. Names and rules are in each screen's own layout.

## Rules
Each circuit can have:
- **Switch these off when it comes on:** an interlock, such as Anchor off when Nav comes on. It waits until the switch unit confirms the new light really has power, which takes about 2 seconds. If the new light shows a fault, the old one stays on. A circuit with no sense wire can't show a fault, so there it only waits.
- **These follow it, on and off:** linked circuits.
- **Switch off after a number of minutes.**
- **Ask before switching from the screen:** a Yes/Cancel question before a tap takes effect.

Rules act on what the switch units report, so they work however a circuit was switched: from this screen, a chart plotter or a unit's console. They run on this screen, so they stop if it's off or fails. Switching itself still works without it. Anything safety-critical belongs in the switch unit firmware instead.

If a rule's switching doesn't get through, the screen tries 4 times over 8 seconds, then shows a red alert. A timer or a sunrise switch-off is tried again after that too. The alert goes when the circuit is as the rule wanted, or when you tap it.

## Build from source
Open the folder in VS Code with the pioarduino extension.
Pick the environment for your screen in the PlatformIO toolbar, then Build and Upload:
- `lcd_5b` for the 5" (1024 x 600). This is the default.
- `lcd_43b` for the 4.3" (800 x 480).

The serial monitor runs at 115200. It logs switching, faults, rules, units found and Wi-Fi. Type `help` for its commands.

### Updating over Wi-Fi
Once the screen is on your Wi-Fi, it takes updates with `espota.py` (it's in the Arduino framework's `tools` folder) at `switch-panel-XXXX.local`, where XXXX is as in its setup network's name. The same log and commands are there over telnet. Each has its own password:
- Each screen makes its own update password at random the first time it starts. It isn't in the firmware, so a firmware file is safe to share.
- The telnet password is made from the update password, but can't be turned back into it.
- To see both, plug in USB and type `password` in the serial monitor. To change them, type `password` and a new update password of 12 to 32 characters. Neither works over Wi-Fi.
- After 3 wrong update passwords, the screen takes no updates for 30 seconds.

Telnet isn't encrypted, so anyone on the same network could see its password and use the log, but not send an update. Only use it on a network you trust.

### Tests
`test/run.sh` runs the firmware of the touchscreen and the switch units together on a computer, on a pretend NMEA 2000 network with pretend relays and fuses. It checks taps, rules, timers, faults, the fault alarm, alerts and lost messages in about 10 seconds. It works on a Mac and on Linux, with zsh and clang. It needs one build of `lcd_5b` first (for the libraries) and the [switch unit's project](https://github.com/petegale/switch-bank-waveshare) next to this one.

GitHub builds both screens' firmware and runs the tests, on Linux and on a Mac, every time something is pushed to `main`.

### Releasing
To release a version, set `FW_VERSION` in `src/main.cpp`, write `release-notes/<version>.md`, update the version under [Download and flash](#download-and-flash) and push. Then on GitHub, open **Actions**, **Release**, **Run workflow** and type the version. It builds and tests everything before publishing.

## Spacing and sizes
Margins and gaps are set at the top of `src/ui.cpp`, in pixels for the 800 x 480 screen.
They're scaled automatically from the screen height, so the 5B gets the same layout at 1.25x.
Font sizes for each screen are in `FONTS_SMALL` and `FONTS_LARGE` in the same file.
The fonts only have plain letters, numbers and punctuation (and the lightbulb), so other characters in names show as `?`.

## Case for the 5" screen
There are two designs. Neither has been printed or tested yet. The STL files are in millimetres, and neither case fits the 4.3" screen.

### One piece
Fewer parts and no glue, so the screen comes out again. It mounts in a panel, or in a U bracket.

![The one-piece case from the front, with the screen in it, and from the back, with the two lugs for a U bracket](docs/case-one-piece.png)

The screen drops in from the front. Four screws through the back go into the board's stand-offs and pull the glass down onto a foam gasket. To reach the USB socket or SD card, undo those four screws and lift the screen out.

- [`one_piece.stl`](case/one_piece.stl): 139 x 100 mm. Print it in PA12 nylon (MJF).
- [`one_piece.step`](case/one_piece.step): the same, to open in a CAD program.
- [`one_piece.py`](case/one_piece.py): the design itself, with its sizes at the top. Change them and run it to make both files again.
- [`BOM_one_piece.txt`](case/BOM_one_piece.txt): everything to buy, with suppliers and prices from December 2026.

Putting it together:
1. Leave the backing paper on the tape around the back of the glass. Without it, the screen sticks in.
2. Fit the connector and breather, and wire the connector to the screen's green terminals. Leave enough slack to lift the screen out.
3. Lay the foam gasket on the ledge and lower the screen in. The USB socket and the touch cable each have a notch.
4. Put a sealing washer on each M2.5 screw and tighten it until it stops. The posts set how far the foam is squeezed.

It needs the same hole in the panel as the two-part case, 131 x 92 mm plus a little clearance, with the panel screws in the same places. For a U bracket, put an M5 insert in each lug. The lugs' faces are flush with the sides, 131 mm apart.

### Two parts
A two-part case for mounting the ESP32-S3-Touch-LCD-5B in a panel, designed to keep water out. The screen is glued in.

Waveshare's 3D model shows the touch cable bulging about 1.5 mm into the rim, on the bottom edge towards the right, seen from the front. Check this before gluing, and file a notch 16 mm wide and 2.5 mm deep there if it touches.

![The case from the front, with the screen in it, and from the back, with the holes for the connector and breather](docs/case.png)

The files are in [`case`](case):
- [`rim.stl`](case/rim.stl): the front rim that holds the screen, 139 x 100 mm. Print it in PA12 nylon (MJF).
- [`rear_case.stl`](case/rear_case.stl): the back, 131 x 92 mm. Print it in 9600 resin (SLA).
- [`BOM_two_part.txt`](case/BOM_two_part.txt): everything to buy, with suppliers and prices from December 2026.

Buy and measure the connector and breather before ordering the prints, as the holes are sized for them.

## Files
- `src/main.cpp`: start-up, the main loop, tanks and the console
- `src/units.cpp`: the switch units heard on NMEA 2000, and each switch's state
- `src/rules.cpp`: switching circuits, checking they switched, rules and timers
- `src/sun_off.cpp`: the sunrise switch-off
- `src/unit_settings.cpp`: the switch units' settings, and giving them to the units
- `src/alerts.cpp`: the alerts and the press-and-hold card
- `src/ui.cpp`: the switch screen, automatic layout, settings and the setup panel
- `src/panel_config.cpp`: the saved layout (JSON in flash) and its checks
- `src/circuits.h`: the default layout
- `src/overlay.cpp`: opens and closes the pop-up panels quickly, without drawing the page behind them again
- `src/pages.cpp`: the battery and tank pages, and the charts
- `src/bmv.cpp`: the Victron battery monitor, over Bluetooth
- `src/history.cpp`: the readings behind the charts, and the clock
- `src/sun.cpp`: sunrise times
- `src/net.cpp`: your Wi-Fi, updates and the log over Wi-Fi
- `src/web.cpp` and `src/web_page.h`: the Wi-Fi access point and the setup page
- `src/unit_msg.h`: the settings and fault messages shared with the switch units (PGN 61184)
- `src/panel_font_*.c`: Montserrat Medium, and SemiBold (`bold`) for switch names and tags
- `src/bulb_icon.c` and `src/warn_icon_*.c`: the lightbulb and warning triangle
- `src/waves.cpp`: the faint wave lines behind the pages
- `src/board.cpp`: screen, touch and backlight set-up. Both boards share pins; only the screen size and timings differ.
- `src/n2k_twai.cpp`: the CAN driver, shared with the switch unit firmware
- `test/`: the tests
- `case/`: the two cases for the 5" screen, and their parts lists

## Not tested yet
Both screens run on the bench with a real switch unit. These haven't been tried yet:
- on the boat, with real loads and a chartplotter on the network
- a sunrise switch-off, or night mode coming on, with a position from a real chartplotter
- the fault alarm with a real blown fuse, or with a siren
- unplugging the network cable, tapping a switch and plugging it back in: nothing should switch by itself

Known problems are in the [issues](https://github.com/petegale/switch-controller/issues).
