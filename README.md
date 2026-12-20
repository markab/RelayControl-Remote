# RelayControl-Remote

A battery-powered touchscreen remote for two [RelayControl](https://github.com/markab/RelayControl) garage door controllers. It shows each door's live state and opens, closes and stops it over your own Wi‑Fi, without Apple Home or Alexa.

<img src="docs/images/closed.png" width="190" alt="Closed, with a Hold to open button"> <img src="docs/images/holding.png" width="190" alt="A ring filling while the button is held"> <img src="docs/images/opening.png" width="190" alt="Opening, the door part-way up, with a Stop button"> <img src="docs/images/unreachable.png" width="190" alt="Can't reach, last seen open"> <img src="docs/images/both.png" width="190" alt="Both doors opening, with a Stop both button">

- Live state of each door, and how far open it is
- Press and hold to open or close; one tap to stop
- Both doors at once, from a page of their own
- Works on battery, and turns itself off when not in use
- Updates over Wi‑Fi, signed, and only when you say so

> **An early version.** Until you trust it, use it where you can see the door. It is a convenience, not a safety device: the door opener's own obstruction sensors still have to work.

**Contents:** [Hardware](#hardware) · [Install](#install) · [Setting up](#setting-up) · [Using it](#using-it) · [Updating](#updating) · [Security](#security) · [Building it yourself](#building-it-yourself) · [What has been tested](#what-has-been-tested) · [License](#license)

## Hardware

[Waveshare ESP32-S3-Touch-AMOLED-1.75C](https://www.waveshare.com/esp32-s3-touch-amoled-1.75c.htm): ESP32‑S3 with 16 MB flash and 8 MB PSRAM, a round 466 × 466 touch AMOLED, battery, speaker and case.

Each controller needs RelayControl 0.1.3 or later.

## Install

On a computer with Chrome or Edge, open **[markab.github.io/RelayControl-Remote](https://markab.github.io/RelayControl-Remote/)**, connect the remote by USB and press Install. Unplug any garage controller first, so you can't pick it by mistake.

This is needed once. After that the remote [updates itself](#updating). You can also [build it yourself](#building-it-yourself).

## Setting up

1. On each controller's web page, open **Security → Remotes**, add a remote, and copy its access code. It is shown once. Each controller needs its own code.
2. Note each controller's hostname, such as `relaycontrol-1a2b.local`: it is on its Wi‑Fi tab. With the hostname, the controller's IP address can change. If the remote is on a different network from the controllers and the name isn't found there, use the IP address and reserve it in your router.
3. The first time it starts, the remote shows a QR code and password for its own hotspot, `Door-Remote-XXXX`. Join it, and open `http://172.31.71.1` if the page doesn't appear by itself.
   A device that ran claude-gadget keeps its saved Wi‑Fi networks, so there the hotspot doesn't open by itself: hold BOOT for 3 seconds.
4. Choose your Wi‑Fi, say whose remote it is if you like (it starts with, say, "Colin's Door Remote"), and enter each door's hostname or IP address, and access code.

To change something later, hold BOOT for 3 seconds. A blank access code keeps the current one, a blank network changes only the doors, and `none` as an address removes that door. The hotspot closes after 5 minutes without use.

The remote's Wi‑Fi must be able to reach the controllers on port 80. If they are on a separate IoT network, your router has to allow it.

## Using it

One page per door, then one for both at once. Swipe sideways to move between them. Double-click BOOT, the small button, for the On battery, Plugged in, Sound, Wi‑Fi, Battery, Device and Factory reset pages; press it once to go back. Swiping never moves between doors and settings.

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
| Touch or BOOT while off or dimmed | Only wakes it |

After a while without use the screen dims but stays on, and the doors stay live. Later the remote says goodbye and powers off; press PWR to start it again. How bright, how dim and how soon are set separately for battery and USB power, on the **On battery** and **Plugged in** pages:

| | On battery | Plugged in |
|---|---|---|
| Brightness | 50% | 50% |
| Dimmed | 20% | 20% |
| Auto-dim | 15 seconds | 30 seconds |
| Power off | 1 minute | 15 minutes |

These are the settings it starts with. With the setup hotspot open it waits at least 5 minutes before powering off. A shorter time makes the battery last longer.

To save battery without powering off, tap PWR: the screen and Wi‑Fi go off. After waking, the buttons appear once the remote has rejoined Wi‑Fi and heard from the door.

## Factory reset

Double-click BOOT, swipe to the last page and hold **Hold to reset** for 5 seconds, until the ring fills. It won't start while a door is moving.

It erases the Wi‑Fi networks, doors, access codes, name, settings and the setup hotspot's password, then restarts as new. The firmware stays at the same version.

If you are giving the remote away, also remove its key on each controller (Security → Remotes). To set it up again yourself, make a new access code for each door.

If the screen doesn't work, reinstall from the [web installer](https://markab.github.io/RelayControl-Remote/) with **Erase device** ticked.

## Updating

Double-click BOOT and swipe to the **Device** page. It looks for a new version the first time you open it, and **Check for update** looks again. If there is one, hold **Hold to install** until the ring fills.

<img src="docs/images/update.png" width="190" alt="The Device page, with a Hold to install button">

- It needs USB power or at least half a battery, and won't start while a door is moving.
- It takes a minute or two and restarts by itself. The doors can't be worked meanwhile.
- If the new version doesn't start, or can't join your Wi‑Fi within 2 minutes, the remote goes back to the one before.

The remote contacts GitHub only when you open the Device page or check for an update.

## Security

- The remote holds a limited key per controller, never an admin password. The key can open, close, stop and read the door, and nothing else.
- Each request is signed with the key, so the key itself never crosses your network. Door states and commands are not encrypted.
- Access codes are never shown again after they are entered. They and your Wi‑Fi password are **stored unencrypted** on the remote, as on most ESP32 devices.
- **If the remote is lost, remove its key on each controller** (Security → Remotes). Anyone holding it can open the doors until you do, and can read your Wi‑Fi password with the right tools, so change that too.
- Updates over Wi‑Fi are only installed if signed with the project's key ([how](docs/RELEASING.md#how-an-update-is-trusted)).
- The setup hotspot has a random password and only opens on first start or when BOOT is held. Its page refuses requests from anywhere but the hotspot.

## Building it yourself

Needs [PlatformIO](https://platformio.org/install/cli).

```bash
pio run
```

With the remote on USB (this replaces whatever firmware is on it):

```bash
pio run -t upload
```

If more than one ESP32 is plugged in, name the remote's port with `--upload-port`, so a garage controller isn't overwritten.

Your build is offered this project's releases. To publish your own, see [docs/RELEASING.md](docs/RELEASING.md).

## What has been tested

On a computer, on every push:

- **The controller client**, the hold timer and the rules for which buttons show: `make -C test/host`
- **The same client against two real RelayControl simulators**, including a controller restarting, going offline, and having the remote's key removed: `make -C test/host sim` (needs Node, and RelayControl checked out beside this repo with `npm ci` run in its `sim` folder)
- **The real screens with a simulated finger**, which also draws every page into `tools/preview/build/out`: `make -C tools/preview`
- **Release packaging**, checked with the remote's own code: `make -C test/host package` (after `pio run`)

**Tried on the device:** the display, touch, the Wi‑Fi setup page, rejoining Wi‑Fi at startup, opening settings with BOOT, powering off by itself on battery, working a real door, and installing an update over Wi‑Fi.

**Not tried on the device yet:** the factory reset, going back by itself from a faulty update, both doors at once, sound, how quickly it reconnects after waking, and battery life.

## How it's put together

| Where | What |
|---|---|
| `lib/rc_client` | The controller client, in plain C: signing, HTTP and the remote protocol ([RelayControl's docs/API.md](https://github.com/markab/RelayControl/blob/main/docs/API.md), "Remotes") |
| `src/doors.cpp` | A task per door that polls it and sends commands |
| `src/door_view.cpp`, `src/hold.h` | What a door's page says and offers, and press-and-hold |
| `src/ui.cpp` | The screens (LVGL 8.4) |
| `src/update.cpp`, `lib/rc_update` | Updates over Wi‑Fi |
| `src/factory_reset.cpp` | Erasing everything saved |
| `src/net.cpp` | Wi‑Fi, and the setup hotspot (WiFiManager) |
| `src/display.cpp`, `power.cpp`, `sound.cpp` | The device itself |

Work happens on `develop`. `main` only moves for a release ([docs/RELEASING.md](docs/RELEASING.md)).

## License

[MIT](LICENSE), except for code from others, which keeps its own license:

| Where | What | License |
|---|---|---|
| `lib/cjson` | [cJSON](https://github.com/DaveGamble/cJSON) | MIT |
| `src/es8311` | Espressif's ES8311 audio driver | Apache 2.0 |
| `installer/vendor/esp-web-tools` | [ESP Web Tools](https://github.com/esphome/esp-web-tools) | Apache 2.0 |

The libraries in `platformio.ini` are downloaded when building, under their own licenses.
