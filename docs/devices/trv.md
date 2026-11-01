# Shelly BLU TRV (SBTR-001AEU)

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

> **Status:** ❌ does not build on ESPHome 2026.9 and later yet · Global pair button: no, use its own pairing.

> The TRV does not currently build against ESPHome 2026.9. See [ROADMAP.md](../../ROADMAP.md).

## Features

- Direct BLE connection to the TRV (no cloud, no gateway)
- Climate entity in Home Assistant (set temperature, on/off, boost)
- Battery, valve position, and temperature sensors
- Passive BTHome broadcast reception (no connection needed for temp/battery updates)
- One-button pairing from Home Assistant
- On-demand BLE connections (preserves TRV battery life)

## Configuration

```yaml
# Minimal configuration
shelly_blu_trv:
  id: my_trv
  ble_client_id: trv_ble

climate:
  - platform: shelly_blu_trv
    name: "Living Room TRV"
    trv_id: my_trv
```

## How it works

The component reverse-engineers the Shelly BLU TRV's BLE protocol:

1. **BTHome v2 broadcasts** (passive, every ~8s): temperature + battery updates
   without any BLE connection
2. **JSON-RPC over BLE GATT** (on-demand): full control via the same protocol
   the Shelly Gateway uses internally
3. **Standard BLE bonding**: secure pairing with no proprietary handshake

## Supported commands

| Command | Description |
|---------|-------------|
| Set temperature | 4°C – 31°C in 0.5°C steps |
| On / Off | Enable or disable the TRV |
| Boost mode | Temporary heating boost |
| Temperature offset | Calibrate the temperature sensor |
| External temperature | Push an external sensor reading |

## Compatibility

Shelly BLU TRV (SBTR-001AEU), firmware v1.0.1: worked on older ESPHome, does not build on ESPHome 2026.9 yet.
