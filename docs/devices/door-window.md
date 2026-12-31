# Shelly BLU Door/Window (SBDW-002C)

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

Shelly documentation: [product page](https://www.shelly.com/blogs/documentation/shellyblu-door-window) · [Bluetooth API](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU/dw)

> **Status:** ✅ pairing, device info and the encrypted values (contact, lux, tilt, battery) and button events confirmed on hardware (2026-12-19) · Global pair button: yes.

## Features

- Window/door contact, brightness (lux), tilt angle and button events via BTHome broadcasts
- Encrypted advertisements (AES-CCM) with an optional `encryption_key`
- Battery level and firmware version
- Both hold encodings are handled (`0xFE` before FW 1.0.20, `0x80` from 1.0.20 on)
- Diagnostic counters for MIC failures and the encryption counter (reboot indicator)
- Purely passive in normal operation — a connection is only made for provisioning or config

## Configuration

> Encrypted devices need their key, also for Home Assistant's BTHome integration — see [Encryption](../encryption.md).

```yaml
shelly_blu_bridge:
  id: ble_bridge

shelly_blu_door_window:
  - id: dw_office
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:00:00:02"

    # Optional — leave out to receive unencrypted advertisements
    # encryption_key: "00112233445566778899AABBCCDDEEFF"

    window:
      name: "Office Window"
    illuminance:
      name: "Office Brightness"
    rotation:
      name: "Office Window Angle"
    battery:
      name: "Office Window Battery"

    on_press:
      then:
        - logger.log: "Door/Window button press"
    on_hold:
      then:
        - logger.log: "Door/Window button hold"
```

Full example: [`examples/door_window.yaml`](../../examples/door_window.yaml).

Pairing and getting the bindkey: see [Pairing and provisioning](../pairing.md).

## Notes

- The device is **trigger-based**: while idle it sends nothing. Brightness is only reported
  together with a reed or button event. Enable `beacon_switch` for periodic frames.
- The brightness in a frame is the device's **last measurement**, not a fresh reading. In one test the
  sensor was covered and the button pressed several times: the old value kept coming, and the new one
  (`0`) appeared after about a minute. The device seems to measure on its own schedule (not measured:
  the exact interval). To see a change quickly, cover or light the sensor, wait a minute, then press the
  button.
- The encryption counter restarts at `0` after every reboot or battery change, so it is
  **not** a replay counter. Deduplication happens via the BTHome packet id.
- The factory BLE passkey of the SBDW-002C is **288466**, not the 526527 of the Shelly BLU
  button family.
