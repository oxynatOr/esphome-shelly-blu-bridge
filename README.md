<div align="center">

<h1><img src="docs/img/banner.webp" alt="BLU Bridge for ESPHome: community-built integration for Shelly BLU devices (unofficial, not affiliated with Shelly)" width="830"></h1>

**Shelly BLU devices in Home Assistant with one ESP32. No gateway, no cloud.**

[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![CI](https://github.com/oxynatOr/esphome-shelly-blu-bridge/actions/workflows/ci.yml/badge.svg)](https://github.com/oxynatOr/esphome-shelly-blu-bridge/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/oxynatOr/esphome-shelly-blu-bridge)](https://github.com/oxynatOr/esphome-shelly-blu-bridge/releases)
[![ESPHome](https://img.shields.io/badge/ESPHome-external%20component-black.svg)](https://esphome.io/components/external_components/)
[![Unofficial](https://img.shields.io/badge/Shelly-unofficial%20%2F%20not%20affiliated-lightgrey.svg)](#legal-notice)

[Devices](#supported-devices) · [Tested combinations](#tested-combinations) · [Quick start](#quick-start) · [Good to know](#good-to-know) · [Documentation](#documentation) · [Changelog](CHANGELOG.md)

<img src="docs/img/flow.svg" alt="Shelly BLU devices talk Bluetooth to the ESP32 bridge, which talks to Home Assistant over Wi-Fi" width="640">

</div>

An ESPHome component that lets an ESP32 receive, pair with and configure Shelly BLU Bluetooth devices and hand them to
Home Assistant.

- **Encrypted:** pairing turns on the device's encryption, if it has one, and reads the key.
- **Configurable:** change device settings from Home Assistant, even on the TRV.
- **One package per device:** copy an example, set the MAC address, done.

Unofficial community project, not affiliated with Shelly, see the [Legal notice](#legal-notice).

> **New in 0.3.0:** the bridge listens during a connection, three new devices, more control over the TRV
> ([changelog](CHANGELOG.md)). **In progress:** firmware updates through the bridge and a shorter gap while it connects. The
> [roadmap](ROADMAP.md) shows the state, and what became of your feedback.

## Supported devices

All of them are confirmed on hardware. Click a device for its page: features, YAML, known limits and links to Shelly's
documentation.

| Device | Model | What you get | Encrypted | Pair button | Package |
|---|---|---|:-:|---|---|
| [Button1](docs/devices/button1.md) | SBBT-002C | Press, double, triple, long; multiclick settings | 🔑 | global | `button1` ¹ |
| [Button Tough 1](docs/devices/button1.md) | SBBT-002C | Press, double, triple, long; multiclick settings | 🔑 | global | `button_tough_1` ¹ |
| [RC Button 4](docs/devices/rc-button-4.md) | SBBT-004CUS | 4 buttons | 🔑 | global | `rc_button_4` |
| [Wall Switch 4](docs/devices/wall-switch-4.md) | SBBT-104CEU | 4 buttons, hold | 🔑 | global | `wall_switch_4` |
| [Remote Control ZB](docs/devices/remote-control-zb.md) | SBRC-005B | Buttons, wheel, channel, magic wand | 🔓 | own | `remote_control_zb` |
| [Door/Window](docs/devices/door-window.md) | SBDW-002C | Contact, lux, tilt, battery | 🔑 | global | `door_window` |
| [Door/Window Outdoor ZB](docs/devices/door-window-zb.md) | SBDW-302C | Contact, tilt, battery; angle threshold | 🔑 | global | `door_window_zb` |
| [Door/Window Mini ZB](docs/devices/door-window-zb.md) | SBDW-203C | Contact, tilt, light level, battery; thresholds | 🔑 | global | `door_window_mini_zb` |
| [H&T ZB](docs/devices/ht.md) | SBHT-203C | Temperature, humidity, battery | 🔑 | own | `ht` |
| [Motion ZB](docs/devices/motion.md) | SBMO-103Z | Motion, light level, battery; sensitivity, hold time | 🔑 | global | `motion` |
| [TRV V1, V2](docs/devices/trv.md) | SBTR-001AEU | Climate entity, boost, calibration, errors, settings | 🔓 | own | `trv` ¹ |

- **Encrypted:** 🔑 the device encrypts its advertisements once it is paired. 🔓 its firmware cannot do that, see
  [Encryption](docs/encryption.md#exceptions).
- **Pair button:** *global* is the one button of the bridge for all devices, *own* is a separate button for this device, see
  [Pairing](docs/pairing.md).
- ¹ also needs `packages/time.yaml`.

The bridge can also set up the Wi-Fi of [Shelly Gen3 devices](docs/rpc-wifi-setup.md) over Bluetooth (confirmed with the
Bulb Gen3).

## Tested combinations

✅ tested on hardware · ➖ not reported yet: [tell us how it went](https://github.com/oxynatOr/esphome-shelly-blu-bridge/issues/new?template=test_report.yml)

| Device | Firmware | C5 | C6 | S3 | C3 | ESP32 | In daily use since |
|---|---|:-:|:-:|:-:|:-:|:-:|---|
| Button1 | v1.0.23 | ✅ | ➖ | ➖ | ➖ | ➖ | |
| Button Tough 1 | | ✅ | ➖ | ➖ | ➖ | ➖ | |
| RC Button 4 | | ✅ | ➖ | ➖ | ➖ | ➖ | autumn 2026 |
| Wall Switch 4 | v1.2.13 | ✅ | ➖ | ➖ | ➖ | ➖ | |
| Remote Control ZB | | ✅ | ➖ | ➖ | ➖ | ➖ | |
| Door/Window | | ✅ | ➖ | ➖ | ➖ | ➖ | |
| Door/Window Outdoor ZB | v1.2.22 | ✅ | ➖ | ➖ | ➖ | ➖ | |
| Door/Window Mini ZB | v1.2.22 | ✅ | ➖ | ➖ | ➖ | ➖ | |
| H&T ZB | | ✅ | ✅ ¹ | ✅ ¹ | ✅ ¹ | ✅ ¹ | mid-November 2026 |
| Motion ZB | v1.2.20 | ✅ | ➖ | ➖ | ➖ | ➖ | |
| TRV V1 | v1.5.2 | ✅ | ➖ | ➖ | ➖ | ➖ | autumn 2026 |
| TRV V2 | v1.5.2 | ✅ ² | ➖ | ➖ | ➖ | ➖ | |

- All boards run the same code. ¹ Tested there (C6: an ESP32-C6 Zero): pairing, key read-back and device info.
- ² Not mounted on a valve: pairing, values, target temperature and on/off work, a boost was refused. See [TRV](docs/devices/trv.md).
- *Firmware* is the tested version, where noted. Others should work, but GATT handles may differ.
- *In daily use* means in my own home, on an ESP32-C5. Your setup may behave differently.
- If the bridge controls your heating, keep an eye on it for the first few days.

## Quick start

You need an ESP32 board from the table in step 1, [ESPHome](https://esphome.io/guides/installing_esphome/) 2026.11.3 or
newer, Home Assistant and a Shelly BLU device. Nothing has to be cloned: ESPHome loads everything from GitHub.

> [!WARNING]
> **Do not use ESPHome 2026.12.0.** With it, an ESP32 can fail to join a WPA2/WPA3 mixed network, reported for a
> FRITZ!Box, a Freebox and OpenWrt (`IE In 4-Way Handshake Differs` in the log). ESPHome 2026.12.1 fixes it, see the
> [ESPHome issue](https://github.com/esphome/esphome/issues/24423). A node that is offline because of this needs the
> new firmware over USB, or over Wi-Fi after you set the router to WPA2 only for the time of the update.

**1. Create a node** in the ESPHome dashboard and replace its content with this. It is the whole node for a Door/Window
sensor, also in [`examples/quick_start.yaml`](examples/quick_start.yaml):

```yaml
substitutions:
  devicename: "shelly-blu-bridge"
  friendly_name: Shelly BLU Bridge

external_components:
  - source: github://oxynatOr/esphome-shelly-blu-bridge@v0.3.0
    components: [shelly_blu_bridge, shelly_blu_door_window]

packages:
  shelly_blu:
    url: https://github.com/oxynatOr/esphome-shelly-blu-bridge
    ref: v0.3.0                       # same version as above
    files:
      - boards/esp32dev.yaml          # your board
      - packages/base.yaml
      - packages/bridge.yaml
      - path: packages/door_window.yaml
        vars:
          slug: office_window         # unique id fragment
          name: Office Window         # name of the device in Home Assistant
          mac: "AA:BB:CC:00:00:02"    # your device's MAC

# Shows the bindkey in the log when you press it
shelly_blu_door_window:
  - id: !extend office_window
    bindkey_log_button:
      name: "Bindkey to log"
      device_id: office_window_device
```

Set the `mac:` of your device ([how to find it](docs/pairing.md#finding-the-mac-address)) and the file of your board:

| Board | File in `boards/` |
|---|---|
| ESP32 (original) | `esp32dev.yaml` |
| ESP32-C3 DevKit | `esp32-c3-devkit.yaml` |
| ESP32-S3 DevKit | `esp32-s3-devkit.yaml` |
| ESP32-C6 DevKit | `esp32-c6-devkit.yaml` |
| ESP32-C5 DevKit | `esp32-c5-devkitc1.yaml` |
| ESP32-C5 case (LEDs, buttons) | `esp32-c5-case.yaml` |

**2. Add the secrets** to your `secrets.yaml`: `wifi_ssid`, `wifi_password`, `ap_password`, `api_encryption_key` and
`ota_encryption_key`. Generate a key for each of the last two with `openssl rand -base64 32`;
[`secrets.yaml.example`](secrets.yaml.example) shows the format.

**3. Install it** on the ESP32 and add the node to Home Assistant.

**4. Pair.** Press **Pair a Shelly BLU device**, put the device into
[pairing mode](docs/pairing.md#putting-the-device-into-pairing-mode) and follow the prompts in the log. If it does not work,
see [Troubleshooting](docs/troubleshooting.md).

If Home Assistant's own BTHome integration also finds the device and asks for its bindkey, press **Bindkey to log** and
copy the key from the log, see [Encryption](docs/encryption.md#showing-the-key).

### Adding more devices

- **Same type:** add the package again under `files:` with a different `slug`, `name` and `mac`.
- **Another type:** take the name from the *Package* column [above](#supported-devices), for example `ht`. Add
  `shelly_blu_ht` to `components:` and `packages/ht.yaml` to `files:`. The Door/Window Mini ZB shares the component
  `shelly_blu_door_window_zb` with the Outdoor ZB.
- **More than 10 paired devices:** raise the [limit](docs/multi-device.md#more-than-10-paired-devices) first.

There is a complete node for every device in [`examples/`](examples/). More in [Several devices](docs/multi-device.md).

### Updating

Change the version in both places of your YAML (`@v0.3.0` and `ref: v0.3.0`) to the new one and install again. The ESP32
keeps keys and passkeys, unless you erase its flash. The [changelog](CHANGELOG.md) says what is new.

## Good to know

<img src="docs/img/setup.svg" alt="The TRV has a two-way connection to the ESP32 bridge. Buttons and sensors only broadcast, to the bridge and to optional Bluetooth proxies such as Shelly plugs or ESP32 devices. Home Assistant gets every copy and counts each message once." width="760">

**More range with Bluetooth proxies.** Buttons and sensors broadcast to everyone in range. Shelly plugs (Gen2 or newer) and
most ESP32 devices with ESPHome can pass that on to Home Assistant next to their normal job. Several of them may hear the
same button press; Home Assistant counts it once. How to set it up:
[Adding Bluetooth proxies](docs/how-it-works.md#adding-bluetooth-proxies).

A few limits come from Bluetooth and the ESP32:

- **Bridge and Bluetooth proxy need two ESP32s.** The bridge and ESPHome's `bluetooth_proxy` use different Bluetooth
  stacks (NimBLE and Bluedroid), and ESP-IDF allows only one per firmware.
- **The TRV always needs the bridge.** It is controlled over a Bluetooth connection, which the bridge opens. Buttons and
  sensors only broadcast, so after pairing a Bluetooth proxy can receive them too. Proxies do not extend the range of the
  bridge itself.
- **A button press can get lost while the bridge connects to another device.** The Bluetooth stack cannot listen while a
  connection is being set up, usually for one to two seconds, with the TRV up to about ten.

**Nothing permanent is written to your devices.** Pairing and settings change the passkey, the key and the settings of a
device. A [factory reset](docs/factory-reset.md) brings back the factory passkey and the default settings. The bridge does
not touch the firmware of the device.

More in [How it works](docs/how-it-works.md).

## Documentation

| Guide | What you will find |
|---|---|
| [Pairing and provisioning](docs/pairing.md) | One pair button for all devices, outcome triggers, reading the bindkey |
| [Encryption](docs/encryption.md) | Where the BTHome key comes from and how to give it to Home Assistant |
| [Several devices](docs/multi-device.md) | Multiple packages on one bridge, Home Assistant sub-devices |
| [How it works](docs/how-it-works.md) | Bridge or Bluetooth proxy, and whether you need the bridge permanently |
| [Troubleshooting](docs/troubleshooting.md) | What to do when pairing fails or values are missing |
| [Factory reset](docs/factory-reset.md) | How to set each device back to its original state |
| [RPC and Wi-Fi setup](docs/rpc-wifi-setup.md) | Wi-Fi provisioning for Shelly Gen3 devices over BLE |
| [Debugging](docs/debugging.md) | Record the Bluetooth traffic (HCI log) for Wireshark |
| [How this was built](docs/how-this-was-built.md) | Where the protocol knowledge comes from |
| [Roadmap](ROADMAP.md) | What is in progress, what comes later, and what became of the feedback |

## Contributing

Issues and pull requests are welcome, especially captures and logs of Shelly BLU models that are not supported yet
(please remove Wi-Fi credentials and encryption keys first). [CONTRIBUTING.md](CONTRIBUTING.md) has the ground rules, the
repository layout and how to build from a local copy.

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
