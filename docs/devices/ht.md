# Shelly BLU H&T ZB (SBHT-203C)

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

Shelly documentation: [product page](https://www.shelly.com/blogs/documentation/shelly-blu-h-t-zb) · [Bluetooth API](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/ht_ZB)

> **Status:** ✅ provisioning (bond, passkey, key read-back), offsets and the encrypted temperature, humidity, battery and button events confirmed on hardware (2026-12-19). Global pair button: not reliable, the device sends its pairing-mode flag too rarely for the bridge to see; use the device's own provisioning button.

## Features

- Temperature, humidity, battery and button events via BTHome broadcasts
- Stale detection: values become unknown when the 60 s beacon stops (see below)
- Encrypted advertisements (AES-CCM) with an optional `encryption_key`
- Firmware version (sent in the first frame after a boot)
- Diagnostic counters for MIC failures and the encryption counter
- Temperature and humidity **offsets** stored in the device, settable from Home Assistant (see below)
- Purely passive in normal operation — a connection is only made for provisioning

## Configuration

> Encrypted devices need their key, also for Home Assistant's BTHome integration — see [Encryption](../encryption.md).

```yaml
shelly_blu_bridge:
  id: ble_bridge

shelly_blu_ht:
  - id: ht_living_room
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:00:00:11"

    # Optional — leave out to receive unencrypted advertisements
    # encryption_key: "00112233445566778899AABBCCDDEEFF"

    temperature:
      name: "Living Room Temperature"
    humidity:
      name: "Living Room Humidity"
    battery:
      name: "Living Room Battery"
    temperature_offset:
      name: "Living Room Temperature Offset"
    humidity_offset:
      name: "Living Room Humidity Offset"
    read_offsets_button:
      name: "Living Room Read Offsets"
    on_press:
      then:
        - logger.log: "H&T button press"
```

Full example: [`examples/ht.yaml`](../../examples/ht.yaml) (package: [`packages/ht.yaml`](../../packages/ht.yaml)).

Pairing and getting the bindkey: see [Pairing and provisioning](../pairing.md).

## What the device sends

Verified on a capture of the official app onboarding (firmware 1.1.4, then 1.2.12):

| BTHome object | Meaning |
|---|---|
| `0x00` | packet id (changes per event; the frame is repeated in a burst) |
| `0x01` | battery, % |
| `0x45` | temperature, sint16 × 0.1 °C (not the usual `0x02`) |
| `0x2E` | humidity, uint8, whole % (not the usual `0x03`) |
| `0x3A` | button, `0x01` = press |
| `0xF0` / `0xF2` | device type `0x0011` / firmware as 3 bytes (`0x01020C` = 1.2.12); only in the first frame after a boot |

The device-info byte is `0x40` unencrypted and `0x41` encrypted.

## Availability

The H&T sends a beacon with battery, humidity and temperature every 60 s (and a longer device-id packet every 60 min). When
that stops, a dead battery or a device out of range would leave the last values in Home Assistant for ever. So:

- `timeout` (default `5min`, `0s` switches it off): after that long without a frame the temperature, humidity and battery
  are published as *unknown*, and a log line says so. The first frame afterwards brings them back.
- `connectivity` (binary sensor, optional): on while the device is heard, off after `timeout`. Handy for an alert.
- Counted from the boot of the bridge, so a device that never shows up goes stale after the same time.
- Frames the bridge cannot decrypt (no key yet, wrong key) do not count; there are no values to keep fresh in that case.

## Offsets

The device stores a temperature offset and a humidity offset that it adds to every measurement
(GATT characteristics `0de178e5-a95d-4988-b042-7145d540a000`, int16 in 0.1 °C, and `…a002`, int16 in 1 %;
both read/write, default 0, from the Shelly BLU API documentation).

- `temperature_offset` (±10 °C, step 0.1) and `humidity_offset` (±20 %, step 1) are Home Assistant numbers. The limits are our
  choice; the documentation names none.
- A change needs a connection. The H&T is reachable after a press on its button and at each of its 60 s beacons, so the bridge
  asks for a press and connects on whichever comes first. It writes the value, reads **both** offsets back and publishes what
  the device reports. A rejected or missed change therefore shows up as the old value.
- `read_offsets_button` reads both offsets without changing anything. `device_info_button` (Read Device Info) does that too and in
  addition logs firmware, bootloader MAC, device time and whether the key on the device is the one the bridge holds, and updates
  `firmware_version`. Both buttons only need a press on the device or its next beacon.
- Until the first read or write both numbers are *unknown*.
- Needs the device to be provisioned (encrypted link, see above) and a finished bond.
- Confirmed on a bridge: write, read back and both numbers updating (temperature offset 1.6 °C, then back to 0).

## Notes

- The factory BLE passkey of the SBHT-203C is **388953**, read from the Shelly debug app log.
- The encryption counter restarts at `0` after a reboot or battery change; deduplication uses the packet id.
- The bridge does not wait for the pairing-mode flag on this model: in live tests it never or only once showed up. Provisioning connects directly; hold the device button while it waits.
- Provisioning runs in three steps: hold the device button while the bridge waits (bond), press it once (passkey is written), press it once more (key read-back). The bridge encrypts every step of it, the passkey write included. Writing the passkey on a plain link is accepted, but the device then drops every later connection with reason 5 (authentication failure), so the key can never be read.
- After the passkey the device sends encrypted advertisements about 25 s later. It does not reboot.
- Not confirmed yet: whether the device refuses connections outside pairing mode, and how often it sends without a button press.
