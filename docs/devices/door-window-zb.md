# Shelly BLU Door/Window Outdoor ZB (SBDW-302C) and Mini ZB (SBDW-203C)

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

> **Status of the Outdoor ZB:** ✅ pairing, encrypted advertisements, contact (open and closed), tilt angle, battery, button press, the info read, writing `angle_threshold` and switching beacon mode on and off confirmed on hardware (ESP32-C5, device firmware 1.2.19; contact, tilt, encryption, the info read and beacon mode also with 1.2.22). Not tried: the Zigbee switch and the `timeout`. Built from a capture of the official app.
>
> **Status of the Mini ZB:** ✅ pairing, encrypted advertisements, contact, tilt angle, all three light levels, battery, button press, the info read, writing the angle, dark and bright thresholds, and beacon mode on and off confirmed on hardware (ESP32-C5, device firmware 1.2.22). Not tried: the Zigbee switch and the `timeout`. Built from the log of the Shelly debug app.

This is not the [Door/Window](door-window.md) (SBDW-002C): use `shelly_blu_door_window_zb` for these two. Shelly's API
documentation describes only a sibling, the [SBDW-103C](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/dw_ZB).
What is taken from there is marked below. The SBDW-103C itself (device type `0x0014`) is not supported yet.

## Features

- Contact, tilt angle, battery and button press via BTHome broadcasts
- Mini ZB only: light level (dark, twilight, bright) and its two thresholds. The Outdoor ZB has no light sensor
- Encrypted advertisements (AES-CCM) after pairing, with the key read back by the bridge
- The settings the device stores, as Home Assistant entities: angle threshold, beacon mode, Zigbee
- Stale detection: the states become unknown when the device goes silent
- Purely passive in normal operation: a connection is only made for pairing, settings and the info read

## Configuration

> Encrypted devices need their key, also for Home Assistant's BTHome integration, see [Encryption](../encryption.md).

```yaml
shelly_blu_bridge:
  id: ble_bridge

shelly_blu_door_window_zb:
  - id: garden_door
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:00:00:21"

    window:
      name: "Garden Door"
    rotation:
      name: "Garden Door Angle"
    battery:
      name: "Garden Door Battery"
    angle_threshold:
      name: "Garden Door Angle Threshold"
    device_info_button:
      name: "Garden Door Read Device Info"
    on_press:
      then:
        - logger.log: "Door sensor button press"
```

The Mini ZB needs its model, and has three more options:

```yaml
shelly_blu_door_window_zb:
  - id: bath_window
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:00:00:20"
    model: SBDW-203C          # default: SBDW-302C, the Outdoor ZB

    window:
      name: "Bath Window"
    light_level:
      name: "Bath Window Light Level"
    dark_threshold:
      name: "Bath Window Dark Threshold"
    bright_threshold:
      name: "Bath Window Bright Threshold"
```

`model` sets the factory PIN used for pairing, so pairing fails with the wrong one. The light options are rejected for the
Outdoor ZB.

Full example: [`examples/door_window_zb.yaml`](../../examples/door_window_zb.yaml) (package: [`packages/door_window_zb.yaml`](../../packages/door_window_zb.yaml)),
Mini ZB: [`examples/door_window_mini_zb.yaml`](../../examples/door_window_mini_zb.yaml) (package: [`packages/door_window_mini_zb.yaml`](../../packages/door_window_mini_zb.yaml)).

## Pairing

Press the bridge's pair button (or this device's `provisioning_button`), then put the sensor into pairing mode: press its
button **4 times**, or hold it for 10 s (SBDW-103C documentation: the LED then blinks every 2 s, for one minute). After that
the bridge asks for one press to write the passkey and for another one to read the key. See
[Pairing and provisioning](../pairing.md).

## What the device sends

| BTHome object | Meaning |
|---|---|
| `0x00` | packet id (changes per event; the frame is repeated in a burst) |
| `0x01` | battery, % |
| `0x2D` | window: `0` closed, `1` open |
| `0x3A` | button, `0x01` = press |
| `0x3F` | tilt angle, 0.1° steps |
| `0x64` | light level, Mini ZB only: `0` dark, `1` twilight, `2` bright |
| `0xF0` / `0xF2` | device type / firmware as 3 bytes, seen in the first frame after a restart of the device |

The device-info byte is `0x40` unencrypted and `0x41` encrypted. The model id in the manufacturer data is `0x0021` for the
Outdoor ZB and `0x0020` for the Mini ZB.

According to the SBDW-103C documentation the closing contact resets the reference of the tilt angle, and after opening the
device waits until the angle has settled before it reports it.

## Settings

| Option | Entity | Values | Default | Characteristic |
|---|---|---|---|---|
| `angle_threshold` | number | 0 to 90° | 1 | `86e7cc43-19f4-4f38-b5ad-1ae586237e2a` |
| `dark_threshold` (Mini ZB) | number | 0 to 10000, about lux | 50 | `c1a32099-32e8-42d8-99bb-b90ce4abe841` |
| `bright_threshold` (Mini ZB) | number | 0 to 10000, about lux | 500 | `c1a32099-32e8-42d8-99bb-b90ce4abe842` |
| `zigbee_switch` | switch | on, off | off | `68348d04-f62c-435d-b075-cc54b9f049cc` |
| `beacon_switch` | switch | on: regular frames (every 60 s according to the SBDW-103C documentation; the log suggests about 30 s) | off | `cb9e957e-952d-4761-a7e1-4416494a5bfa` |

- Angles below the threshold are reported as 0 (SBDW-103C documentation): with a high threshold a small tilt never shows. Seen on hardware with a threshold of 39°: 77.0°, 88.0° and 79.2° while open, 0.0° again on closing.
- The device is only reachable right after it sent something. A change therefore waits for a press on its button (or a
  window event), and the bridge then connects. Afterwards it reads every setting back and shows what the device reports.
- `device_info_button` reads all of them without changing anything.
- Pair the device first: the settings are written on an encrypted link.

## Availability

- `timeout` (default `130min`, `0s` switches it off): after that long without a frame, window, angle, light level and battery become
  *unknown*. The default assumes the hourly frame documented for the SBDW-103C. If the states become unknown while the
  device works, raise it.
- `connectivity` (binary sensor, optional): on while the device is heard, off after `timeout`.

## Notes

- The factory BLE passkey is **33645** (`033645`) for the Outdoor ZB and **854519** for the Mini ZB, from the logs of the
  Shelly debug app.
- Outdoor ZB: the first encrypted frame in the capture came 108 s after the passkey was written. The app had kept the connection open;
  the device dropped it after 84 s.
