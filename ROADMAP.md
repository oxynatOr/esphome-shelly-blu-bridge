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
| TRV V1, V2 | SBTR-001AEU | Pairing, status, target, boost, on/off, calibration, errors and clock on hardware (firmware v1.5.2); advertisements unencrypted; schedules in the TRV itself not supported, use Home Assistant; V2 tested unmounted only (no boost, no calibration) |

## In progress

Not in a release yet. Not everything that happens here shows up as a commit right away: changes that touch the Bluetooth
connection first run on my own devices.

| What | State |
|---|---|
| Firmware updates of the BLU devices through the bridge | Prototype. Updates installed on the Remote Control ZB, the Door/Window Outdoor ZB and the TRV V2; other models and more tests of interrupted updates are open |
| Shorter time in which the bridge does not listen while it connects to the TRV | Written, hardware test open |
| A new target temperature stays in Home Assistant while the TRV has not received it yet | Written, hardware test open. Today the old value shows again until the TRV confirms the new one |
| Thread safety: all device logic and entity updates in `loop()`, only NimBLE calls and a small event queue in the BLE callbacks | Partly done: 0.3.0 moved the pairing results, several entities and the writes to flash |

## Where reports help most

Use the [test report form](https://github.com/oxynatOr/esphome-shelly-blu-bridge/issues/new?template=test_report.yml), also when something does not work.

- A TRV V2 that is mounted on a valve: boost and calibration
- Any device on an ESP32, S3, C3 or C6. So far only the H&T ZB was tried there

## What became of the feedback

Articles about earlier versions named some weak points. This is where they stand:

| Feedback | State |
|---|---|
| The bridge hears nothing while it is connected to a device | ✅ 0.3.0: it listens during a connection. A gap remains while a connection is set up: the Bluetooth stack cannot do both at once. It can get shorter, but not disappear, see [How it works](docs/how-it-works.md) |
| Changing a device feels risky | ✅ Nothing permanent is written: a [factory reset](docs/factory-reset.md) brings back the factory passkey and settings. 0.3.0 has the steps for every device |
| The TRV needs more testing before it runs the heating | 🟡 0.3.0: many fixes, tests out of range and of failed pairing, a first test of the V2 |
| Hardly tested on boards other than the ESP32-C5 | 🟡 The README shows what was [tested where](README.md#tested-combinations). More boards need reports |
| The bridge cannot be a Bluetooth proxy at the same time | ❌ Not with ESPHome's `bluetooth_proxy`: it needs another Bluetooth stack, and a firmware can contain only one. The docs explain [why](docs/how-it-works.md), and how to go back to a proxy after pairing |

## Later

- [ ] The schedules stored in the TRV itself, which also run without Home Assistant. Schedules in Home Assistant work today, with automations
- [ ] More Shelly BLU models once a capture of each is available
- [ ] Documentation of the pairing flow per device, with the log output to expect
- [ ] Pairing status LED patterns that work without Home Assistant

## Done

- [x] Port `shelly_blu_trv` to the current ESPHome climate and string APIs (tested on hardware)
- [x] CI: `esphome config` for every example, compile for door_window, c5_case and trv (`.github/workflows/ci.yml`)
- [x] Host-side unit tests (BTHome parser, UUID tables, base64url, RPC frame, NVS record) that run in CI
- [x] A board file for a purpose-built case with status/pair LEDs and buttons (`boards/esp32-c5-case.yaml`)
