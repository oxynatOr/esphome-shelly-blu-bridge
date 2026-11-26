# Shelly BLU Button1 (SBBT-002C) and Button Tough 1

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

> **Status:** Button1 ✅ (firmware v1.0.23) · Button Tough 1 🟡 (found by the global pair button, bonded, key read; also provisioning with key rotation, device info, time sync, locate, multiclick and buzzer level confirmed; events after pairing not yet confirmed) · Global pair button: works for both; not needed for plain events.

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
- No pairing needed for button events (BTHome broadcasts)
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
3. **No pairing needed for events**: Button broadcasts work immediately
4. **Pairing needed for config**: Button must be paired once for writing settings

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
