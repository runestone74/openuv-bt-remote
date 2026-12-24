# BT Remote and OpenUV Remote

Private wireless remote for an OpenUV radio and a Bluetooth remote. This tree contains:

- **BT Remote**, the OpenUV app on the radio. The name is generic so the same radio app can later talk to another Bluetooth remote, such as a Garmin. No Garmin app is included.
- **OpenUV Remote**, the Flipper Zero app for official stock firmware 1.5.1 (API 88.2).

The radio app is the Bluetooth LE central. The remote advertises the BT Remote service. The radio finds that service, connects, and exchanges a small length-prefixed protocol: a 128 x 128 colour screen, a 16-colour palette, and radio keys.

The firmware LCD cannot be read back, and the monitor key injector is not available to user apps. BT Remote therefore draws its own radio-control screen, keeps that colour framebuffer, and operates the radio through the public app API.

## What works

- The radio app scans for the BT Remote service and reconnects after a drop.
- The remote receives the colour screen and shows it.
- Flipper keys are programmable. Defaults are listed below.
- Hold-to-talk PTT1 and PTT2 are in the protocol. The radio ends transmit on release, on a lost hold refresh, after 60 seconds, or when the link drops.
- The physical PTT keys still work while BT Remote is open.

## Screen

The radio screen is 128 x 128 colour. The Flipper screen is 128 x 64. OpenUV Remote uses landscape orientation.

The radio sends the full 128 x 128 frame. The Flipper shows one half at a time at full resolution, 128 x 64:

- Upper half: radio rows 0 to 63
- Lower half: radio rows 64 to 127

Colours are shown as simulated grayscale. Each colour becomes a luminance, then an ordered dither whose pattern depends on hue, so theme colours with similar brightness stay distinct. Invert flips every output bit after dithering.

## Default Flipper buttons

| Flipper button | Default action |
| --- | --- |
| OK | Radio PTT1, hold to talk |
| Up | Radio Up |
| Down | Radio Down |
| Left | Show the upper half |
| Right | Show the lower half |
| Back | Radio EXIT |

Hold Back to open the OpenUV Remote settings. That hold is reserved so the button map can always be edited.

## Reprogram the buttons

1. Hold Back on the mirror screen.
2. Open **Button map**.
3. Choose a Flipper button.
4. Choose the new action.

Each button can be set to a radio key, PTT1, PTT2, upper half, lower half, invert, settings, exit, or none. The map is saved on the Flipper SD card as `apps_data/openuv_remote/buttons.cfg`. **Restore defaults** puts the table above back. **Invert** is also in the settings menu.

A button set to PTT1 or PTT2 transmits only while that button is held.

## Radio keys

On the radio, while BT Remote is open:

- Up / Down step the channel or frequency
- Digits enter a frequency, MENU confirms it
- MENU otherwise starts or stops scan
- V/M switches VFO and memory
- `*` toggles wide and narrow
- EXIT leaves the app
- The radio's own PTT keys transmit and leave the app open

A remote EXIT clears a frequency entry. It does not close BT Remote.

## Protocol

Messages are `u16le length`, then that many bytes: type and payload.

| Type | Direction | Meaning |
| --- | --- | --- |
| HELLO / READY | radio / remote | protocol version |
| PALETTE | radio to remote | 16 RGB565 colours |
| FRAME, TILE, FRAME_END | radio to remote | 16 x 8 tiles, 4 bits per pixel |
| KEY | remote to radio | key and action: tap, long, press, release |
| PING / PONG | either | keepalive |
| BYE | either | session end |

Service UUID `a7c4e210-5b8d-4f31-9c6a-2d1e8f0b4a71`. Characteristic UUID `a7c4e211-5b8d-4f31-9c6a-2d1e8f0b4a71`. The characteristic accepts writes and sends notifications. No pairing.

Keys: 0-9, `*`, `#`, MENU, UP, DOWN, EXIT, V/M, A/B, LAMP, PTT1, PTT2.

## Install

Do not flash a radio or a Flipper from this tree unless you choose to do that yourself. These builds have not been tried on hardware.

### Radio

1. Build `build/bt_remote.bin` with the OpenUV app toolchain, or use the OpenUV app page and the sources in `openuv/bt_remote`.
2. Install the app on a radio running OpenUV 1.0.25 or later with Bluetooth LE scan.
3. Open MENU, BLUETOOTH, BT REMOTE.

The app needs `BT_Raw`. A Bluetooth build without LE scan cannot find a remote.

### Flipper

1. Build `openuv_remote.fap` with ufbt against official firmware 1.5.1.
2. Copy the FAP to the Flipper SD card under `apps/Bluetooth/`.
3. Turn Bluetooth on, then open Apps, Bluetooth, OpenUV Remote.

Start OpenUV Remote first, then open BT Remote on the radio.

## Build and test

```sh
make test
make openuv
make flipper
```

`make test` runs host tests for message packing, screen tiles, keys including PTT press and release, reconnect, grayscale, invert, and the half-screen crop.

`make openuv` needs the OpenUV 1.0.25 sources and the site compiler. Defaults: `/tmp/src/openuv-fork` and `/tmp/openuv-site/toolchain`.

`make flipper` needs ufbt and the 1.5.1 SDK.

## Limitations

- Not tested on a real radio or Flipper. The wireless link can fail on hardware even when both apps build.
- Official Flipper firmware can only be a Bluetooth peripheral. The radio must scan and connect.
- BT Remote cannot mirror the stock main screen or inject keys into the firmware key handler.
- Remote PTT1 and PTT2 both transmit on the selected side. The public app API cannot swap to the other VFO the way the physical PTT-B key does.
- Remote transmit uses `RADIO_StartTx`. The radio still refuses a frequency, mode, or calibration that is not allowed to transmit. Use a dummy load when trying transmit.
- A first full screen is 128 tiles, so the first picture can take about a second. Later updates send changed tiles only.
- The Flipper advertisement name is `UVREM`, because a 128-bit service UUID leaves little room in the advertisement.
- Another remote can use this protocol later. This repository does not contain a Garmin app.

## Placeholders

Examples use generic names such as `N0CALL-9`. Do not put a personal callsign, pager ID, or secret in the saved button map.

## Support

If you find this project useful and want to support ongoing development, you can [buy me a coffee on Ko-fi](https://ko-fi.com/runestone74).
