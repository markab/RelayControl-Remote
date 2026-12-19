# RelayControl-Remote

A battery-powered touchscreen remote for two [RelayControl](https://github.com/markab/RelayControl) garage door controllers. It shows each door's live state and opens, closes and stops it over your own Wi‑Fi, without Apple Home or Alexa.

<img src="docs/images/closed.png" width="190" alt="Closed, with a Hold to open button"> <img src="docs/images/holding.png" width="190" alt="A ring filling while the button is held"> <img src="docs/images/opening.png" width="190" alt="Opening, 42% open, with a Stop button"> <img src="docs/images/unreachable.png" width="190" alt="Can't reach, last seen open"> <img src="docs/images/both.png" width="190" alt="Both doors opening, with a Stop both button">

**Status: first version, running on the device but not yet tried with a real door** (see [What has been tested](#what-has-been-tested)). The pictures above are drawn by the real screen code on a computer.

## Hardware

[Waveshare ESP32-S3-Touch-AMOLED-1.75C](https://www.waveshare.com/esp32-s3-touch-amoled-1.75c.htm): ESP32‑S3 with 16 MB flash and 8 MB PSRAM, a round 466 × 466 touch AMOLED, battery, speaker and case.

Each controller needs RelayControl 0.1.3 or later.

## Using it

One page per door, then one for both at once. Swipe sideways to move between them. Double-click BOOT, the small button, for the Settings, Sound, Wi‑Fi, Battery and Device pages; press it once to go back. Swiping never moves between doors and settings.

- **Open** and **Close:** press and hold for a second, until the ring around the edge fills: clockwise to open, anticlockwise to close. Letting go, sliding off or swiping cancels it.
- **Stop:** a tap.
- **Both doors:** the third page opens, closes or stops both with one button. Open and Close need both doors answering and neither moving, and only move a door that isn't already there. Stop is offered if either is moving.
- **The picture** shows how far open the door is.
- **Can't reach:** the last known state is shown greyed, and Open and Close are not offered. Stop stays for up to 30 seconds if the door was last seen moving.
- **"No reply: check the door":** the command was sent but no answer came back, so the door may or may not have moved. It is never sent again by itself.

| Control | Does |
|---|---|
| PWR tap | Screen on or off |
| PWR held 2 s | Power off (press it to power on) |
| BOOT tap | Check the doors now (in settings: back to the doors) |
| BOOT double-click | Open settings |
| BOOT held 3 s | Open the setup hotspot |
| Touch while off or dimmed | Only wakes it: that touch never presses a button |

On battery, the screen goes off when idle and Wi‑Fi goes with it. After waking, the buttons appear once the remote has rejoined Wi‑Fi and heard from the door. On USB it dims instead and stays connected.

On battery it also powers off after 30 minutes without use; press PWR to start it again. Change the time, or turn this off, with **Power off** on the Settings page.

## Build and flash

Needs [PlatformIO](https://platformio.org/install/cli).

```bash
pio run
```

With the remote on USB (this replaces whatever firmware is on it):

```bash
pio run -t upload
```

If more than one ESP32 is plugged in, name the remote's port with `--upload-port`, so a garage controller isn't overwritten.

## Setting up

1. On each controller's web page, open **Security → Remotes**, add a remote, and copy its access code. It is shown once. Each controller needs its own code.
2. Note each controller's hostname, such as `relaycontrol-1a2b.local`: it is on its Wi‑Fi tab. With the hostname, the controller's IP address can change. If the remote is on a different network from the controllers and the name isn't found there, use the IP address and reserve it in your router.
3. The first time it starts, the remote shows a QR code and password for its own hotspot, `Door-Remote-XXXX`. Join it, and open `http://172.31.71.1` if the page doesn't appear by itself.
   A device that ran claude-gadget keeps its saved Wi‑Fi networks, so there the hotspot doesn't open by itself: hold BOOT for 3 seconds.
4. Choose your Wi‑Fi, and enter each door's hostname or IP address, and access code.

To change something later, hold BOOT for 3 seconds. A blank access code keeps the current one, a blank network changes only the doors, and `none` as an address removes that door. The hotspot closes after 5 minutes without use.

The remote's Wi‑Fi must be able to reach the controllers on port 80. If they are on a separate IoT network, your router has to allow it.

## Security

- The remote holds a limited key per controller, never an admin password. The key can open, close, stop and read the door, and nothing else.
- Each request is signed with the key, so the key itself never crosses your network. Door states and commands are not encrypted.
- Access codes are never shown again after they are entered. They and your Wi‑Fi password are **stored unencrypted** on the remote, as on most ESP32 devices.
- **If the remote is lost, remove its key on each controller** (Security → Remotes). Anyone holding it can open the doors until you do, and can read your Wi‑Fi password with the right tools, so change that too.
- The setup hotspot has a random password and only opens on first start or when BOOT is held. Its page refuses requests from anywhere but the hotspot.

## What has been tested

On a computer, on every push:

- **The controller client**, the hold timer and the rules for which buttons show: `make -C test/host`
- **The same client against two real RelayControl simulators**, including a controller restarting, going offline, and having the remote's key removed: `make -C test/host sim` (needs Node, and RelayControl checked out beside this repo with `npm ci` run in its `sim` folder)
- **The real screens with a simulated finger**, which also draws every page into `tools/preview/build/out`: `make -C tools/preview`

**Tried on the device:** the display, touch, the Wi‑Fi setup page, rejoining Wi‑Fi at startup, opening settings with BOOT, and powering off by itself on battery.

**Not tried on the device yet:** a real door, sound, how quickly it reconnects after waking, and battery life.

## How it's put together

| Where | What |
|---|---|
| `lib/rc_client` | The controller client, in plain C: signing, HTTP and the remote protocol ([RelayControl's docs/API.md](https://github.com/markab/RelayControl/blob/main/docs/API.md), "Remotes") |
| `src/doors.cpp` | A task per door that polls it and sends commands |
| `src/door_view.cpp`, `src/hold.h` | What a door's page says and offers, and press-and-hold |
| `src/ui.cpp` | The screens (LVGL 8.4) |
| `src/net.cpp` | Wi‑Fi, and the setup hotspot (WiFiManager) |
| `src/display.cpp`, `power.cpp`, `sound.cpp` | The device itself |

Not built yet: listing the controllers on your network to pick from, over-the-air updates (the flash layout already has room for two firmware slots), and a web installer.

Work happens on `develop`. `main` only moves for a release.
