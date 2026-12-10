<div align="center">

# Shelly BLU Bridge

**Shelly BLU devices in Home Assistant with one ESP32. No gateway, no cloud.**

[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![CI](https://github.com/oxynatOr/esphome-shelly-blu-bridge/actions/workflows/ci.yml/badge.svg)](https://github.com/oxynatOr/esphome-shelly-blu-bridge/actions/workflows/ci.yml)
[![ESPHome](https://img.shields.io/badge/ESPHome-external%20component-black.svg)](https://esphome.io/components/external_components/)
[![Unofficial](https://img.shields.io/badge/Shelly-unofficial%20%2F%20not%20affiliated-lightgrey.svg)](#legal-notice)

[Quick start](#quick-start) · [Devices](#supported-devices) · [Documentation](#documentation) · [Changelog](CHANGELOG.md)

<img src="docs/img/flow.svg" alt="Shelly BLU devices talk Bluetooth to the ESP32 bridge, which talks to Home Assistant over Wi-Fi" width="640">

</div>

An **unofficial ESPHome component** that lets an ESP32 receive, pair with and configure
**Shelly BLU** Bluetooth devices and hand them to **Home Assistant**.

| 🔒 Encrypted | 🎛️ Configurable | 📦 Plug and play |
|---|---|---|
| Pairing reads the device's bindkey and prints it for Home Assistant | Change device settings from Home Assistant, even on the TRV | One package per device: copy an example, set the MAC |

> **Not affiliated with Shelly.** Independent, community-made open-source project; "Shelly" and
> "Shelly BLU" are trademarks of their owners, used only to name compatible devices. See the
> [Legal notice](#legal-notice).

## Supported devices

> **Status:** ✅ confirmed on hardware · 🟡 works in parts, or checked by capture analysis only · 🧪 not tested · ❌ known not to work

| Device | Model | Status | Global pair button | What you get |
|---|---|---|---|---|
| [Shelly BLU Door/Window](docs/devices/door-window.md) | SBDW-002C | 🟡 | yes | Contact, lux, tilt, button, battery; encrypted advertisements; pairing and key read-back |
| [Shelly BLU H&T ZB](docs/devices/ht.md) | SBHT-203C | 🟡 | no, use its own button | Temperature, humidity, battery, button received (confirmed); provisioning and key read-back confirmed; encrypted advertisements capture-verified |
| [Shelly BLU Button1](docs/devices/button1.md) | SBBT-002C | ✅ | not needed | Press/double/triple/long events, battery, multiclick settings |
| [Shelly BLU Button Tough 1](docs/devices/button1.md) | – | 🟡 | yes | Events, settings, provisioning |
| [Shelly BLU RC Button 4](docs/devices/rc-button-4.md) | SBBT-004CUS | 🟡 | yes | 4 buttons, secure mode, provisioning |
| [Shelly BLU Wall Switch 4](docs/devices/wall-switch-4.md) | SBBT-104CEU | ✅ | yes | 4 buttons, secure mode, provisioning, press/double/triple/long/hold (confirmed on hardware) |
| [Shelly BLU Remote Control ZB](docs/devices/remote-control-zb.md) | SBRC-005B | 🟡 | no, use its own button | Buttons, wheel, channel and magic wand received (no encrypted advertisements, no pairing needed to receive) |
| [Shelly BLU TRV](docs/devices/trv.md) | SBTR-001AEU | 🟡 | no, use its own button | Climate control. Pairing, status, target temperature, boost, on/off, calibration, error sensors and clock sync run on hardware (ESPHome 2026.11, firmware v1.5.2) |
| Shelly Gen3 devices (e.g. Bulb Gen3) | – | ✅ | not needed | [Generic BLE RPC and Wi-Fi setup](docs/rpc-wifi-setup.md). Verified on an ESP32-C5 with a Bulb Gen3 (`Shelly.GetDeviceInfo`, `WiFi.SetConfig`). Needs the GATT server in NimBLE, which the component switches on when the YAML uses `rpc_call` or `wifi_setup` ([why](docs/rpc-wifi-setup.md#build-option-for-the-bulb-gen3)) |

The *global pair button* only works for models that announce pairing mode in their advertisements
(flag confirmed on Button1, Door/Window, RC Button 4 and Wall Switch 4). For the others, use the device's own
provisioning button; see [Pairing and provisioning](docs/pairing.md).

## Quick Start

A node is built from small building blocks that you include with `packages:`:

| Folder | What it is |
|---|---|
| `boards/` | The hardware: `esp32dev`, `esp32-c6-devkit`, `esp32-c5-devkitc1`, `esp32-c5-case` |
| `packages/base.yaml` | Logging, API, OTA, Wi-Fi and the NimBLE settings |
| `packages/bridge.yaml` | The bridge itself, with one pair button for every device (always required) |
| `packages/<device>.yaml` | One file per device type; include it once per physical device |
| `examples/` | A complete node for each device, and `multi_device.yaml` with several |

1. Copy `secrets.yaml.example` to `secrets.yaml` next to your node file and fill it in.
2. Copy an example from `examples/` and change the MAC address (`mac:`) to your device's.
3. Pick your board in the `boards/` line, flash, and press **Pair a Shelly BLU device** in Home Assistant.

```yaml
substitutions:
  devicename: "shelly-blu-bridge"
  friendly_name: Shelly BLU Bridge

external_components:
  - source: github://oxynatOr/esphome-shelly-blu-bridge@main
    components: [shelly_blu_bridge, shelly_blu_door_window]   # plus the device components you use

packages:
  board: !include boards/esp32-c6-devkit.yaml
  base: !include packages/base.yaml
  bridge: !include packages/bridge.yaml
  office_window: !include
    file: packages/door_window.yaml
    vars:
      slug: office_window          # unique id fragment
      name: Office Window          # name of the device in Home Assistant
      mac: "AA:BB:CC:00:00:02"
```

Include the same package again with different `vars` for every further device of that type.
Component names: `shelly_blu_bridge` (the bridge, always required), `shelly_blu_trv`, `shelly_blu_button1`,
`shelly_blu_button_tough_1`, `shelly_blu_rc_button_4`, `shelly_blu_wall_switch_4`, `shelly_blu_remote_control_zb`,
`shelly_blu_door_window`, `shelly_blu_ht`. The packages are plain YAML; if you prefer to write the component
blocks yourself, each device page under [Documentation](#documentation) shows them in full.

**Encryption:** once set up, Shelly BLU devices encrypt their BTHome advertisements. Home Assistant's
BTHome integration then asks for the device's bindkey before it will add it. The bridge reads that key
from the device during pairing, stores it in flash (NVS) and prints it to the log, so you can copy it
into Home Assistant. See [Encryption](docs/encryption.md).

**Pairing for encryption** (Door/Window, H&T, RC Button 4, Wall Switch 4, Button Tough 1):
press the pair button first, then put the device into pairing mode and follow the prompts in
the log or the pairing status sensor. The H&T uses its own provisioning button instead of the
global one. Button1 events need no pairing at all, and the Remote Control ZB sends unencrypted
and needs none to be received.

## How the pieces fit together

- **The bridge node** (this component) is an ESP32 that runs its own NimBLE stack. It receives the
  advertisements of the devices you configure and turns them into Home Assistant entities, pairs and
  encrypts devices, writes their settings, and controls devices that need a connection (the TRV).
- **Encryption:** pairing reads the device's bindkey. The bridge uses it for its own entities, and you
  give the same key to Home Assistant's **BTHome** integration (see [Encryption](docs/encryption.md)).
- **Bluetooth proxies (optional):** further ESP32 nodes running ESPHome's `bluetooth_proxy` extend the
  range for Home Assistant's BTHome integration. They are separate nodes.

> [!WARNING]
> A bridge node **cannot also be a Bluetooth proxy.** The bridge uses the NimBLE host, while
> `esp32_ble`, `esp32_ble_tracker`, `bluetooth_proxy` and `ble_client` use Bluedroid, and ESP-IDF
> allows only one host per build. The configuration check rejects the combination. Use a second
> ESP32 for the proxy.

> [!NOTE]
> The bridge talks to **one device at a time** and does not scan while a connection is open
> (pairing, changing settings, TRV commands). Advertisements sent in that moment are missed.

## Documentation

| Topic | |
|---|---|
| Door/Window, H&T ZB, Button1 / Button Tough 1, RC Button 4, Wall Switch 4, Remote Control ZB, TRV | one page each, see [Supported devices](#supported-devices) |
| [Encryption](docs/encryption.md) | The BTHome key: where it comes from, Home Assistant, YAML |
| [Pairing and provisioning](docs/pairing.md) | One pair button for every device, pairing outcome triggers, reading the bindkey |
| [Several devices on one bridge](docs/multi-device.md) | Multiple packages, Home Assistant sub-devices |
| [Generic RPC and Wi-Fi setup](docs/rpc-wifi-setup.md) | Wi-Fi provisioning for Shelly Gen3 devices over BLE |
| [Debugging](docs/debugging.md) | Recording the Bluetooth traffic (HCI log) for Wireshark |
| [How this was built](docs/how-this-was-built.md) | Where the protocol knowledge comes from |
| [Roadmap](ROADMAP.md) | Where this is going |

## Hardware requirements

| Component | Notes |
|-----------|-------|
| ESP32-C6 DevKit | Recommended (~5 €). ESP32-C5 also works; ESP32-C3 is untested |
| One or more Shelly BLU devices | See [Supported devices](#supported-devices) |
| Home Assistant | With the ESPHome integration |

## Compatibility

| Board | Status |
|-------|--------|
| ESP32-C6 | ✅ Recommended |
| ESP32-C3 | Should work (untested, no board file or example yet) |
| ESP32-C5 | ✅ Tested |
| ESP32 (original) | Should work (untested) |
| ESP32-S3 | Should work (untested) |

| Device | Firmware | Status |
|--------|----------|--------|
| Shelly BLU TRV (SBTR-001AEU) | v1.5.2 | 🟡 pairing, status and the commands of the climate entity and buttons verified |
| Shelly BLU Button1 (SBBT-002C) | v1.0.23 | ✅ Fully tested |
| Other firmware versions | — | Should work (GATT handles may differ) |

## Contributing

Issues and pull requests are welcome, especially captures and logs of Shelly BLU models that are
not supported yet (please remove Wi-Fi credentials and encryption keys first). The ground rules are
in [CONTRIBUTING.md](CONTRIBUTING.md), the history in [CHANGELOG.md](CHANGELOG.md).

## License

[MIT](LICENSE) © 2026 oxynatOr. You may use, modify and redistribute the code, including
commercially, as long as the copyright notice is kept.

## Legal notice

- **No affiliation.** This project is independent. It is not affiliated with, authorized,
  maintained, sponsored or endorsed by Shelly, Allterco Robotics or any of their affiliates.
- **Trademarks.** "Shelly", "Shelly BLU" and related names, logos and product names are the
  property of their respective owners. They are used only to identify compatible products
  (nominative use); no ownership or endorsement is implied. This repository does not use Shelly
  logos or artwork.
- **No Shelly code.** The repository contains no Shelly firmware, app code or proprietary
  material. The protocol handling is based on Shelly's public BLE documentation, the open
  [BTHome](https://bthome.io/) specification and observation of the author's own devices.
- **Use at your own risk.** The software is provided "as is", without warranty of any kind (see the
  MIT license). Provisioning and configuration write to your devices (for example a new BLE
  passkey) and can change their behaviour, and may affect warranty or support from the
  manufacturer. Do not rely on it for safety-relevant functions, and be careful when controlling
  heating (TRV).
- **Your devices only.** Use it with devices you own. Do not publish encryption keys or Wi-Fi
  data from your devices.
