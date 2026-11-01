# Shelly BLU Button1 (SBBT-002C) and Button Tough 1

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

> **Status:** Button1 ✅ (firmware v1.0.23) · Button Tough 1 🟡 (found by the global pair button, bonded, key read; events after pairing and settings not yet confirmed) · Global pair button: works for both; not needed for plain events.

Also covers the **Button Tough 1** (`shelly_blu_button_tough_1`), which uses the same protocol.

## Features

- Receive button events (press, double, triple, long, hold) via BTHome broadcasts
- Battery level monitoring
- **Configure button settings** from Home Assistant:
  - **Multiclick Speed**: Adjust double/triple-click detection speed (800ms -> 55ms)
  - **Max Clicks** is currently reserved/undocumented on firmware v1.0.23 and intentionally disabled
  - More settings coming soon (buzzer, beacon mode, etc.)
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
    
    # Optional: Cycle button to change multiclick speed (0→1→2→3→4→5→0)
    multiclick_button:
      name: "Cycle Multiclick Speed"
    
    # Optional: Button press events
    on_press:
      then:
        - logger.log: "Button pressed!"

# Optional: Direct speed selection buttons
button:
  - platform: template
    name: "Set Speed 0 (800ms)"
    on_press:
      - lambda: "id(my_button)->set_multiclick_speed(0);"
  - platform: template
    name: "Set Speed 3 (150ms)"
    on_press:
      - lambda: "id(my_button)->set_multiclick_speed(3);"
```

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
| **Buzzer** | *Coming soon* | Enable/disable beep on press |
| **Beacon Mode** | *Coming soon* | Enable/disable BLE beacon |

## Compatibility

Shelly BLU Button1 (SBBT-002C), firmware v1.0.23: fully tested. Other firmware versions should work
(GATT handles may differ).
