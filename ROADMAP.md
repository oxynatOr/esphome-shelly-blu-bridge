# Roadmap

Shelly BLU Bridge is a hobby project; this list shows direction, not promises or dates.

## Supported today

| Device | Model | Status |
|---|---|---|
| Door/Window | SBDW-002C | Passive BTHome (encrypted), pairing and key read-back |
| Door/Window Outdoor ZB | SBDW-302C | Passive BTHome (encrypted), pairing and settings, confirmed on hardware |
| Door/Window Mini ZB | SBDW-203C | Same component, with light level, confirmed on hardware |
| H&T ZB | SBHT-203C | Passive BTHome (encrypted), provisioning, key read-back and offsets, confirmed on hardware |
| Motion ZB | SBMO-103Z | Passive BTHome (encrypted), provisioning and settings, confirmed on hardware |
| Button1 | SBBT-002C | Events (encrypted), settings, provisioning |
| Button Tough 1 | | Events, settings, provisioning |
| RC Button 4 | SBBT-004CUS | Events, secure mode, provisioning |
| Wall Switch 4 | SBBT-104CEU | Events, secure mode, provisioning, confirmed on hardware |
| Remote Control ZB | SBRC-005B | Buttons and wheel; Just-Works bond, no encrypted advertisements |
| TRV V1, V2 | SBTR-001AEU | Pairing, status, target, boost, on/off, calibration, errors and clock on hardware (firmware v1.5.2); advertisements unencrypted; schedules to follow; V2 tested unmounted only (no boost, no calibration) |

## Next

- [ ] Thread safety: run all device logic and entity updates in `loop()`, leaving only NimBLE calls and a small event queue in the BLE callbacks
- [x] Port `shelly_blu_trv` to the current ESPHome climate and string APIs (tested on hardware)
- [x] CI: `esphome config` for every example, compile for door_window and c5_case (`.github/workflows/ci.yml`)
- [x] Host-side unit tests (BTHome parser, UUID tables, base64url, RPC frame, NVS record) that run in CI
- [x] A board file for a purpose-built case with status/pair LEDs and buttons (`boards/esp32-c5-case.yaml`)

## Later

- [ ] More Shelly BLU models once a capture of each is available
- [ ] Documentation of the pairing flow per device, with the log output to expect
- [ ] Pairing status LED patterns that work without Home Assistant