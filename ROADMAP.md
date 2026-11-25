# Roadmap

Shelly BLU Bridge is a hobby project; this list shows direction, not promises or dates.

## Supported today

| Device | Model | Status |
|---|---|---|
| Door/Window | SBDW-002C | Passive BTHome (encrypted), pairing and key read-back |
| H&T ZB | SBHT-203C | Passive BTHome (encrypted), decoded from a capture; not yet run on hardware |
| Button1 | SBBT-002C | Events and settings |
| Button Tough 1 | | Events, settings, provisioning |
| RC Button 4 | SBBT-004CUS | Events, secure mode, provisioning |
| Wall Switch 4 | SBBT-104CEU | Scaffolded from a capture, awaiting a hardware test |
| Remote Control ZB | SBRC-005B | Buttons and wheel; Just-Works bond, no encrypted advertisements |
| TRV | SBTR-001AEU | Pairing and status verified on hardware (2026.11, firmware v1.5.2); commands, errors, clock and schedules to follow |

## Next

- [ ] Thread safety: run all device logic and entity updates in `loop()`, leaving only NimBLE calls and a small event queue in the BLE callbacks
- [x] Port `shelly_blu_trv` to the current ESPHome climate and string APIs (compiles; hardware test pending)
- [x] CI: `esphome config` for every example, compile for door_window and c5_case (`.github/workflows/ci.yml`; not yet run on GitHub, nothing is pushed)
- [x] Host-side unit tests (BTHome parser, UUID tables, base64url, RPC frame, NVS record) that run in CI
- [ ] A board file for a purpose-built case with status/pair LEDs and buttons

## Later

- [ ] More Shelly BLU models (Motion) once a capture of each is available
- [ ] Documentation of the pairing flow per device, with the log output to expect
- [ ] Pairing status LED patterns that work without Home Assistant