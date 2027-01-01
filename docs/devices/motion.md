# Shelly BLU Motion ZB (SBMO-103Z)

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

Shelly documentation: [Bluetooth API](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/BluMotionZB)

> **Status:** ✅ confirmed on hardware (ESP32-C5, device firmware 1.2.20): pairing, encrypted advertisements, motion and clear, light level, button, beacon mode, and changing hold time, sensitivity, LED and the bright threshold. Not tried: `zigbee_switch`, writing `dark_threshold`, and the `timeout`. Built from a capture of the official app and the [Shelly API documentation](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/BluMotionZB).

## Features

- Motion, light level (dark, twilight, bright), battery and button press via BTHome broadcasts
- Encrypted advertisements (AES-CCM) after pairing, with the key read back by the bridge
- The settings the device stores, as Home Assistant entities: hold time, sensitivity, LED, light thresholds, beacon mode, Zigbee
- Stale detection: the states become unknown when the device goes silent (see below)
- Purely passive in normal operation: a connection is only made for pairing, settings and the info read

## Configuration

> Encrypted devices need their key, also for Home Assistant's BTHome integration, see [Encryption](../encryption.md).

```yaml
shelly_blu_bridge:
  id: ble_bridge

shelly_blu_motion:
  - id: hallway_motion
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:00:00:12"

    motion:
      name: "Hallway Motion"
    light_level:
      name: "Hallway Light Level"
    battery:
      name: "Hallway Motion Battery"
    hold_time:
      name: "Hallway Motion Hold Time"
    motion_sensitivity:
      name: "Hallway Motion Sensitivity"
    device_info_button:
      name: "Hallway Motion Read Device Info"
    on_press:
      then:
        - logger.log: "Motion button press"
```

Full example: [`examples/motion.yaml`](../../examples/motion.yaml) (package: [`packages/motion.yaml`](../../packages/motion.yaml)).

## Pairing

Press the bridge's pair button (or this device's `provisioning_button`), then put the sensor into pairing mode: press its
button **4 times**, or hold it for 10 s. The LED blinks blue about every 1.5 s, for one minute. After that the bridge asks for
one press to write the passkey and, about 15 s later, for another one to read the key. See [Pairing and provisioning](../pairing.md).

The bridge waits for the pairing-mode flag in the advertisements on purpose: the sensor also advertises on every motion, and
connecting then would be too early.

## What the device sends

| BTHome object | Meaning |
|---|---|
| `0x00` | packet id (changes per event; the frame is repeated in a burst of about one second) |
| `0x01` | battery, % |
| `0x21` | motion: `1` detected, `0` clear. Not in the frame of a button press |
| `0x64` | light level: `0` dark, `1` twilight, `2` bright |
| `0x3A` | button, `0x01` = press (the only event) |
| `0xF0` / `0xF2` | device type `0x0013` / firmware as 3 bytes (`0x010214` = 1.2.20) |

The device-info byte is `0x44` unencrypted and `0x45` encrypted.

The device reports motion once, then again only after it was clear. It is clear when nothing moved for the hold time
(60 s by default). If the bridge misses the "clear" frame, for example while it connects to another device, the motion sensor
stays on until the next periodic frame: up to 15 minutes, or 30 seconds in beacon mode.
The periodic frame carries the current motion state, so a `detected` in the log every 30 s is the same motion, not a new one.

## Settings

| Option | Entity | Values | Default | Characteristic |
|---|---|---|---|---|
| `hold_time` | number | 1 to 3600 s | 60 | `219a1ecc-2567-4378-9dbd-0c97d10630ad` |
| `motion_sensitivity` | select | low, medium, high | medium | `21b5b57b-da8d-4ea4-baf8-7654a2214650` |
| `led_level` | select | off, low, high | low | `24f52308-6cc6-4065-acf0-1d4574d9ba0f` |
| `dark_threshold` | number | 0 to 10000, about lux | 50 | `c1a32099-32e8-42d8-99bb-b90ce4abe841` |
| `bright_threshold` | number | 0 to 10000, about lux | 500 | `c1a32099-32e8-42d8-99bb-b90ce4abe842` |
| `zigbee_switch` | switch | on, off | off | `68348d04-f62c-435d-b075-cc54b9f049cc` |
| `beacon_switch` | switch | on: a frame every 30 s, off: every 15 min | off | `cb9e957e-952d-4761-a7e1-4416494a5bfa` |

- The number limits are our choice; the documentation names none.
- The device is only reachable right after it sent something. A change therefore waits up to 75 s for a press on its button (or
  a motion event), and the bridge then connects. Changes made while it waits go out on the same connection, except the beacon
  mode, which has its own.
- After writing, the bridge reads every setting back and shows what the device reports. A rejected or missed change shows up as
  the old value.
- `device_info_button` reads all of them without changing anything, and logs firmware, bootloader MAC, device time and
  whether the key on the device is the one the bridge holds.
- Until the first read or write after a restart of the bridge the settings are *unknown*. The beacon mode is remembered.
- Pair the device first: the settings are written on an encrypted link.

## Availability

- `timeout` (default `35min`, `0s` switches it off): after that long without a frame, motion, light level and battery become
  *unknown*. The default covers two of the 15-minute frames. In beacon mode a few minutes are enough.
- `connectivity` (binary sensor, optional): on while the device is heard, off after `timeout`.
- Frames the bridge cannot decrypt do not count.

## Notes

- The factory BLE passkey is **858990**. The Shelly debug app writes it to switch the encryption off again: the device then sends
  plain frames and its key reads as zeros. A new passkey creates a new key each time, also when the number is the same as before.
- The capture shows encrypted frames 34 s after the passkey was written. The device can take over a minute to drop the
  connection by itself; the bridge does not wait for that.
- The device has no find-my-device function and no lux value.
- The first-generation Shelly BLU Motion (SBMO-003Z) is a different model and is not supported by this component.
