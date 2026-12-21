<div align="center">

<h1><img src="docs/img/banner.webp" alt="BLU Bridge for ESPHome: community-built integration for Shelly BLU devices (unofficial, not affiliated with Shelly)" width="830"></h1>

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
| Pairing reads the device's bindkey; a button shows it for Home Assistant | Change device settings from Home Assistant, even on the TRV | One package per device: copy an example, set the MAC |

> **Not affiliated with Shelly.** Independent, community-made open-source project; "Shelly" and
> "Shelly BLU" are trademarks of their owners, used only to name compatible devices. See the
> [Legal notice](#legal-notice).

## Supported devices

✅ confirmed on hardware · 🟡 works in parts, or capture-verified only · 🧪 not tested · ❌ does not work

| Device | Model | Status | Pairing | Highlights |
|---|---|:-:|---|---|
| [Button1](docs/devices/button1.md) | SBBT-002C | ✅ | not needed | Press, double, triple, long; multiclick settings |
| [Wall Switch 4](docs/devices/wall-switch-4.md) | SBBT-104CEU | ✅ | global button | 4 buttons, hold, secure mode |
| [Door/Window](docs/devices/door-window.md) | SBDW-002C | ✅ | global button | Contact, lux, tilt, battery; encrypted |
| [H&T ZB](docs/devices/ht.md) | SBHT-203C | ✅ | own button | Temperature, humidity, battery; key read-back |
| [Button Tough 1](docs/devices/button1.md) | – | ✅ | global button | Events, settings, provisioning |
| [RC Button 4](docs/devices/rc-button-4.md) | SBBT-004CUS | ✅ | global button | 4 buttons, secure mode |
| [Remote Control ZB](docs/devices/remote-control-zb.md) | SBRC-005B | ✅ | own button | Buttons, wheel, channel, magic wand; unencrypted |
| [TRV](docs/devices/trv.md) | SBTR-001AEU | ✅ | own button | Climate entity, boost, calibration, errors, clock sync; unencrypted |
| [Gen3 devices](docs/rpc-wifi-setup.md) (Bulb Gen3) | – | ✅ | not needed | Generic BLE RPC and Wi-Fi setup |

Click a device for its page: what you get, the YAML, tested firmware and known limits. The *global pair
button* only works for models that announce pairing mode in their advertisements; the others use the
device's own provisioning button. See [Pairing and provisioning](docs/pairing.md).

## Quick start

You need an ESP32 board (see [Hardware](#hardware-and-compatibility)), [ESPHome](https://esphome.io/guides/installing_esphome/)
and a Shelly BLU device.

**1. Get the files.** The node is built from small YAML packages, so work from a copy of this repository:

```bash
git clone https://github.com/oxynatOr/esphome-shelly-blu-bridge.git
cd esphome-shelly-blu-bridge
```

**2. Add your secrets.** Copy `secrets.yaml.example` to `secrets.yaml` next to the example you build and fill it
in (Wi-Fi, API key, OTA key).

**3. Pick an example and make it yours.** Copy a file from [`examples/`](examples/) (one per device, plus
`multi_device.yaml`), set the `mac:` of your device and the board line (`esp32dev`, `esp32-c3-devkit`, `esp32-s3-devkit`,
`esp32-c6-devkit`, `esp32-c5-devkitc1` or `esp32-c5-case`). This is the whole node for a Door/Window sensor:

```yaml
substitutions:
  devicename: "shelly-blu-door-window"
  friendly_name: Shelly BLU Bridge Door Window

external_components:        # the code is fetched from GitHub when you compile
  - source: github://oxynatOr/esphome-shelly-blu-bridge@main
    components: [shelly_blu_bridge, shelly_blu_door_window]

packages:
  board: !include ../boards/esp32dev.yaml
  base: !include ../packages/base.yaml
  bridge: !include ../packages/bridge.yaml
  office_window: !include
    file: ../packages/door_window.yaml
    vars:
      slug: office_window          # unique id fragment
      name: Office Window          # name of the device in Home Assistant
      mac: "AA:BB:CC:00:00:02"     # your device's MAC
```

**4. Flash it.**

```bash
esphome run examples/door_window.yaml
```

**5. Pair.** Add the node to Home Assistant, press **Pair a Shelly BLU device** and put the device into
pairing mode. Follow the prompts in the log; details in [Pairing](docs/pairing.md).

> [!TIP]
> Shelly BLU devices encrypt their BTHome advertisements once set up, and Home Assistant's BTHome integration
> then asks for the device's **bindkey**. The bridge reads it during pairing, keeps it in flash and prints it
> to the log when you press its [bindkey button](docs/encryption.md#showing-the-key). The [TRV](docs/devices/trv.md) (firmware v1.5.2) and the
> [Remote Control ZB](docs/devices/remote-control-zb.md) have no bindkey and stay unencrypted,
> apparently a limitation of their firmware. See [Encryption](docs/encryption.md).

### More devices

Include the same package again with different `vars` for another device of that type. For another type,
add its component to `components:` and include its package:

| Device | Component | Package |
|---|---|---|
| Door/Window | `shelly_blu_door_window` | `packages/door_window.yaml` |
| H&T ZB | `shelly_blu_ht` | `packages/ht.yaml` |
| Button1 | `shelly_blu_button1` | `packages/button1.yaml` |
| Button Tough 1 | `shelly_blu_button_tough_1` | `packages/button_tough_1.yaml` |
| RC Button 4 | `shelly_blu_rc_button_4` | `packages/rc_button_4.yaml` |
| Wall Switch 4 | `shelly_blu_wall_switch_4` | `packages/wall_switch_4.yaml` |
| Remote Control ZB | `shelly_blu_remote_control_zb` | `packages/remote_control_zb.yaml` |
| TRV | `shelly_blu_trv` | `packages/trv.yaml` |

`shelly_blu_bridge` is always needed. The H&T, TRV and Remote Control ZB are paired with their own
provisioning button instead of the global one; Button1 and the Remote Control ZB need no pairing to be
received. Prefer to write the blocks yourself? Each device page shows them in full.

<details>
<summary>What is in this repository</summary>

| Folder | What it is |
|---|---|
| `boards/` | The hardware: `esp32dev`, `esp32-c3-devkit`, `esp32-s3-devkit`, `esp32-c6-devkit`, `esp32-c5-devkitc1`, `esp32-c5-case` |
| `packages/base.yaml` | Logging, API, OTA, Wi-Fi and the NimBLE settings |
| `packages/bridge.yaml` | The bridge itself, with one pair button for every device (always required) |
| `packages/<device>.yaml` | One file per device type; include it once per physical device |
| `examples/` | A complete node for each device, and `multi_device.yaml` with several |

</details>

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

**Per device:** [Door/Window](docs/devices/door-window.md) · [H&T ZB](docs/devices/ht.md) ·
[Button1 / Button Tough 1](docs/devices/button1.md) · [RC Button 4](docs/devices/rc-button-4.md) ·
[Wall Switch 4](docs/devices/wall-switch-4.md) · [Remote Control ZB](docs/devices/remote-control-zb.md) ·
[TRV](docs/devices/trv.md)

| | Guide | What you will find |
|:-:|---|---|
| 🔐 | [Encryption](docs/encryption.md) | Where the BTHome key comes from and how to give it to Home Assistant |
| 🤝 | [Pairing and provisioning](docs/pairing.md) | One pair button for all devices, outcome triggers, reading the bindkey |
| 🧩 | [Several devices](docs/multi-device.md) | Multiple packages on one bridge, Home Assistant sub-devices |
| 📶 | [RPC and Wi-Fi setup](docs/rpc-wifi-setup.md) | Wi-Fi provisioning for Shelly Gen3 devices over BLE |
| 🐞 | [Debugging](docs/debugging.md) | Record the Bluetooth traffic (HCI log) for Wireshark |
| 🛠️ | [How this was built](docs/how-this-was-built.md) | Where the protocol knowledge comes from |
| 🗺️ | [Roadmap](ROADMAP.md) | Where this is going |

## Hardware and compatibility

You need an ESP32 board, a Shelly BLU device and Home Assistant with the ESPHome integration. The bridge
runs the NimBLE stack, so it needs a Bluetooth LE chip with ESP-IDF support; any of these will do:

| Board | Board file | In CI | Status |
|---|---|:-:|---|
| ESP32-C5 DevKit | `esp32-c5-devkitc1` | config only | ✅ Tested |
| ESP32-C5 case (LEDs, buttons) | `esp32-c5-case` | ✅ | ✅ Tested |
| ESP32-C6 DevKit | `esp32-c6-devkit` | – | ✅ Tested with an ESP32-C6 Zero: pairing, key read-back, device info |
| ESP32 (original) | `esp32dev` | ✅ | ✅ Tested: pairing, key read-back, device info |
| ESP32-S3 DevKit | `esp32-s3-devkit` | – | ✅ Tested: pairing, key read-back, device info |
| ESP32-C3 DevKit | `esp32-c3-devkit` | – | ✅ Tested: pairing, key read-back, device info |

> [!NOTE]
> *In CI* means the example is compiled (✅) or only checked with `esphome config`. A bridge node cannot also be a
> Bluetooth proxy, see [How the pieces fit together](#how-the-pieces-fit-together).

Shelly firmware that has been tested; other versions should work, but GATT handles may differ:

| Device | Firmware | Status |
|---|---|---|
| TRV (SBTR-001AEU) | v1.5.2 | ✅ pairing, status, values and the commands of the climate entity and buttons |
| Button1 (SBBT-002C) | v1.0.23 | ✅ fully tested |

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
