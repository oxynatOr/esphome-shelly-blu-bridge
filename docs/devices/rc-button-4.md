# Shelly BLU RC Button 4 (SBBT-004CUS)

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

Shelly documentation: [product page](https://www.shelly.com/blogs/documentation/shelly-blu-rc-button-4) · [Bluetooth API](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU/wall_us)

> **Status:** ✅ pairing and the encrypted events `press`, `double_press`, `triple_press`, `long_press` and `hold` confirmed on hardware (2026-12-19) · Global pair button: yes.

## Features

- Receive events for 4 buttons via BTHome broadcasts
- Battery level monitoring
- Secure mode support (bonded + encrypted advertisements)
- One-time provisioning and device-info read are press-gated (physical short press required)

## Configuration

> Encrypted devices need their key, also for Home Assistant's BTHome integration — see [Encryption](../encryption.md).

```yaml
shelly_blu_bridge:
  id: ble_bridge

shelly_blu_rc_button_4:
  - id: rc4
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:00:00:01"

    # passkey: the new PIN that provisioning writes (default: the bridge-wide passkey, or 123456).
    # passkey: 654321
    # The factory PIN of the SBBT-004CUS.
    ble_passkey: 521241

    # Optional after provisioning / from Shelly app
    # encryption_key: "FFEEDDCCBBAA99887766554433221100"

    battery:
      name: "RC4 Battery"

    provisioning_button:
      name: "RC4 Start Provisioning"
    device_info_button:
      name: "RC4 Read Device Info"

    on_button_1_press:
      then:
        - logger.log: "RC4 button 1 press"
    on_button_2_press:
      then:
        - logger.log: "RC4 button 2 press"
    on_button_3_press:
      then:
        - logger.log: "RC4 button 3 press"
    on_button_4_press:
      then:
        - logger.log: "RC4 button 4 press"
```

Pairing: see [Pairing and provisioning](../pairing.md).
