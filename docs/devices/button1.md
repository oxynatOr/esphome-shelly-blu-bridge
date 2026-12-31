# Shelly BLU Button1 (SBBT-002C) and Button Tough 1

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

Shelly documentation: [Button1](https://www.shelly.com/blogs/documentation/shellyblu-button1) · [Button Tough 1](https://www.shelly.com/blogs/documentation/shelly-blu-button-tough-1) · [Bluetooth API](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU/button)

> **Status:** Button1 ✅ (firmware v1.0.23) · Button Tough 1 ✅ (pairing with and without key rotation, device info, time sync, locate, multiclick, buzzer level and the encrypted events `press`, `double_press`, `triple_press` and `long_press` confirmed) · Global pair button: works for both. Pair the button to encrypt its events.

Also covers the **Button Tough 1** (`shelly_blu_button_tough_1`), which uses the same protocol.

## Features

- Receive button events (press, double, triple, long, hold) via BTHome broadcasts
- Battery level monitoring
- **Configure button settings** from Home Assistant:
  - **Multiclick Speed**: Adjust double/triple-click detection speed (800ms -> 55ms)
  - **Max Clicks** is currently reserved/undocumented on firmware v1.0.23 and intentionally disabled
  - **Buzzer** and **Beacon Mode** switches, **Find** (locate) and **Sync Time** buttons: see
    [`packages/button1.yaml`](../../packages/button1.yaml) and
    [`packages/button_tough_1.yaml`](../../packages/button_tough_1.yaml)
- **Encrypted events** after pairing (AES-CCM); an unpaired button also works, but sends its events unencrypted
- Optional connection for configuration changes

## Configuration

> Encrypted devices need their key, also for Home Assistant's BTHome integration — see [Encryption](../encryption.md).

```yaml
# BLE Bridge (required for all devices)
shelly_blu_bridge:
  id: ble_bridge

# Button configuration
shelly_blu_button1:
  - id: my_button
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:DD:EE:FF"  # Your button's MAC
    
    # Optional: Battery sensor
    battery:
      name: "Button Battery"
    
    # Optional: pick the multiclick speed directly (800 ms ... 55 ms)
    multiclick_select:
      name: "Multiclick Speed"
    
    # Optional: Button press events
    on_press:
      then:
        - logger.log: "Button pressed!"
```

`ble_passkey` is only needed when the PIN the device bonds with is neither the factory one nor the one the bridge remembers from the last provisioning (a device reset by hand, a passkey set through the Shelly app).

See [`examples/`](../../examples/) for complete configurations.

Use `shelly_blu_button1` and `shelly_blu_button_tough_1` in configurations.
Use `shelly_blu_rc_button_4` for Shelly BLU RC Button 4.

## How it works

The component leverages the button's BLE protocol:

1. **BTHome v2 broadcasts** (passive, on button press): button events (press, 
   double, triple, long, hold) + battery level without any BLE connection
2. **BLE GATT configuration** (optional, on-demand): Write settings to the button
   - **Race condition solved**: Button auto-encrypts within ~7-16ms after connection
   - **Solution**: Start immediate service discovery before encryption switches GATT profile
   - **Result**: Config characteristics visible, settings can be written successfully
3. **Events work without pairing, but unencrypted**: anyone in range can read and forge them
4. **Pair the button (recommended)**: it then encrypts its events, and the bridge can write its settings

## Supported settings

| Setting | Values | Description |
|---------|--------|-------------|
| **Multiclick Speed** | 0-5 | Detection speed for double/triple-clicks |
|  | `0`: 800ms | Slowest (long pause between clicks) |
|  | `1`: 550ms | Slow |
|  | `2`: 300ms | Medium |
|  | `3`: 150ms | Fast (default) |
|  | `4`: 90ms | Very fast |
|  | `5`: 55ms | Fastest (quick consecutive clicks) |
| **Max Clicks** | Reserved/disabled | Firmware v1.0.23 uses reserved/undocumented behavior; config is intentionally disabled |
| **Buzzer** | `buzzer_switch` | Enable/disable beep on press |
| **Beacon Mode** | `beacon_switch` | Enable/disable the BLE beacon (locate needs it on) |

## Compatibility

Shelly BLU Button1 (SBBT-002C), firmware v1.0.23: fully tested. Other firmware versions should work
(GATT handles may differ).
