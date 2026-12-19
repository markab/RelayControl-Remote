# RelayControl-Remote

A wall-mounted touchscreen remote for [RelayControl](https://github.com/markab/RelayControl) garage door controllers. It shows each door's live state and opens, closes and stops it over the home Wi‑Fi, without going through Apple Home or Alexa.

**Status: planning.** Nothing here runs yet.

## Hardware

[Waveshare ESP32-S3-Touch-AMOLED-2.41](https://www.waveshare.com/esp32-s3-touch-amoled-2.41.htm): ESP32‑S3 with 16 MB flash and 8 MB PSRAM, a 2.41" 600 × 450 AMOLED (RM690B0, QSPI) with capacitive touch (FT6336), powered over USB‑C.

## Design

- **Two doors, one screen.** A tile per controller with its name and state (closed, opening, open, closing, stopped), and a stop button while the door moves.
- **No accidental opens.** Opening takes a press-and-hold, not a tap.
- **Talks to the controllers' web API** over Wi‑Fi, and finds them on the network by name.
- **Its own limited key on each controller.** The remote never holds a controller's admin password. Each controller issues a remote access key that allows door open, close, stop and status only, and can be revoked on its own. Commands are signed with the key, so the key never crosses the network. This needs a RelayControl change that isn't built yet.
- **Always on USB power.** The screen dims when idle and wakes on touch.
- **Signed over-the-air updates**, the same way RelayControl does them.

## Branches

Work happens on `develop`. `main` only moves for a release.
