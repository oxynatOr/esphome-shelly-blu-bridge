# Shelly BLU Wall Switch 4 (SBBT-104CEU)

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

Shelly documentation: [product page](https://www.shelly.com/blogs/documentation/shelly-blu-wall-switch-4-zb) · [Bluetooth API](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/button22_ZB)

> **Status:** ✅ pairing, provisioning, key read-back, `device_info_button` and the encrypted events `press`, `double_press`, `triple_press`, `long_press` and `hold` on all four buttons confirmed on hardware (2026-11-15). `long_double_press` is confirmed on button 1; `long_double_press` on the other buttons and `long_triple_press` are not yet seen · Global pair button: yes (the device advertises the pairing-mode flag).

## Features

- Receive events for 4 buttons via BTHome broadcasts
- Battery level monitoring
- Secure mode support (bonded + encrypted advertisements)
- Provisioning waits for the pairing-mode flag, then bonds (Just Works), writes your passkey and reads the key back. Every step after the bond runs on an encrypted link, like the official app does; a passkey written on a plain link makes the device drop all later connections (reason 5)
- Events per button: `press`, `double_press`, `triple_press`, `long_press`, `long_double_press`, `long_triple_press`, `hold` (the [API page](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/button22_ZB) lists no release event). `press`, `double_press`, `triple_press`, `long_press`, `long_double_press` (button 1) and `hold` are confirmed on hardware. Several buttons can report different events in the same frame (one `hold` while another reports `long_press`)
- Not offered: the multiclick entities. The characteristic table read from the device has no multiclick characteristic (`35c8…`). Beacon mode, factory reset and BTHome sample exist
- `locate_button` does **not work** on the WS4 (tested on hardware, firmware 1.2.13, beacon mode on): the bridge connects, encrypts and writes, and the device answers with an error. The API page lists "Find my device" (`5b026510-…`) for the Zigbee variants, but the characteristic table read from this device does not contain it. The option is still accepted so existing configs keep validating; do not expect the device to beep.

## Configuration

> Encrypted devices need their key, also for Home Assistant's BTHome integration — see [Encryption](../encryption.md).

```yaml
shelly_blu_bridge:
  id: ble_bridge

shelly_blu_wall_switch_4:
  - id: ws4
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:00:00:01"

    # passkey: the new PIN that provisioning writes (default: the bridge-wide passkey, or 123456).
    # passkey: 654321
    # The factory PIN of the SBBT-104CEU.
    ble_passkey: 91797

    # Optional after provisioning / from Shelly app
    # encryption_key: "FFEEDDCCBBAA99887766554433221100"

    battery:
      name: "WS4 Battery"

    provisioning_button:
      name: "WS4 Start Provisioning"
    device_info_button:
      name: "WS4 Read Device Info"
    # Experimental, see above: the device may not have the characteristic.
    # locate_button:
    #   name: "WS4 Locate"

    on_button_1_press:
      then:
        - logger.log: "WS4 button 1 press"
    on_button_2_press:
      then:
        - logger.log: "WS4 button 2 press"
    on_button_3_press:
      then:
        - logger.log: "WS4 button 3 press"
    on_button_4_press:
      then:
        - logger.log: "WS4 button 4 press"
```

Pairing mode (one minute, the LED blinks once every 2 s): press any button 4 times, or hold two buttons together for 10 s. Then see [Pairing and provisioning](../pairing.md).

### Gestures that start a mode of the device

Some press patterns are not button events but switch the device into a mode for one minute. During that time it sends
no button events (what it queued is sent in one frame afterwards), and its LED blinks. That looks like a hang but is not one:

| Gesture | Mode | LED |
|---|---|---|
| any button 4 times, or two buttons held together for 10 s | BLE pairing | once every 2 s |
| any button 5 times | Zigbee steering | twice every 2 s |
| 3 presses, the third held (or 2 short presses, then a hold) | Zigbee Find & Bind | twice every 2 s |

So a long triple press (`long_triple_press`) collides with Find & Bind and is hard to trigger on purpose; it was not seen on hardware. Wait a minute and the device is back to normal.

Buttons 1 and 3 are the top row, 2 and 4 the bottom row. `device_info_button` reads by UUID (the button family's fixed handles return other characteristics on this model): after a short press it logs firmware, bootloader MAC, device time, the beacon flag and whether the key on the device matches the stored one (the key itself is never printed).
