# Shelly BLU TRV (SBTR-001AEU)

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

> **Status:** ✅ pairing, status, BTHome values, target temperature and boost (set and clear) confirmed on hardware (ESPHome 2026.12.1, firmware v1.5.2); on/off, calibrate and the clock sync are tried on the device. The BTHome advertisements are not encrypted · Global pair button: no, use its own pairing.

## Features

- Direct BLE connection to the TRV (no cloud, no gateway)
- Climate entity in Home Assistant (set temperature, on/off, boost)
- Battery, valve position, and temperature sensors
- What the TRV reports as wrong (not calibrated, back cover open, battery low, external temperature missing), as text
  and as a problem sensor; a button to start the calibration
- The TRV's clock is set from the ESP (it starts at 00:00 after every restart, and its schedules need the time)
- Passive BTHome broadcast reception (no connection needed for temp/battery updates)
- One-button pairing from Home Assistant
- On-demand BLE connections (preserves TRV battery life)

## Configuration

```yaml
# Minimal configuration
shelly_blu_bridge:
  id: ble_bridge

shelly_blu_trv:
  - id: my_trv
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:00:00:04"
    climate:
      name: "Living Room TRV"
    pairing_button:
      name: "Living Room TRV Start Pairing"
```

Pairing: factory-reset the TRV (remove the batteries, wait 10 s, reinsert) and press *Start Pairing*. A complete
node: [`examples/trv.yaml`](../../examples/trv.yaml).

Optional entities of `shelly_blu_trv:` (see `packages/trv.yaml` for all of them in use):

| Key | What it is |
|-----|------------|
| `status_interval` | how often the bridge connects to read the status (valve position, errors, clock); default `5min`, at least `30s`. Every connection costs battery |
| `problem_status_interval` | the same while the TRV reports an error, default `1min`, at least `15s`. The errors are only in the status, not in the BTHome packets |
| `errors` | text sensor: `none`, or `not_calibrated`, `not_mounted`, `battery_low`, `ext_temp_missing` |
| `problem` | binary sensor, on while any of those is reported |
| `calibrate_button` | starts the calibration (up to 10 s; the status is read again afterwards) |
| `time_id` | a `time:` component (`packages/time.yaml`): the TRV's clock is set from it after the bridge started and then daily |
| `time_sync_button` | sets the clock now (needs `time_id`) |
| `probe_encryption_button` | diagnostic, see below |

## Encryption

The link is encrypted: the TRV is bonded, and every control characteristic is "write bonded". The BTHome
advertisements are another matter. The other BLU devices switch them to AES-CCM by writing a passkey to a
characteristic and reading the key from another one. The TRV page of the Shelly BLE documentation lists neither
characteristic, and its BTHome data has no mention of encryption, so the TRV most likely sends in the clear only.
`probe_encryption_button` asks the paired TRV for the key characteristic (`eb0fb41b-af4b-4724-a6f9-974f55aba81a`) and
logs whether it is there (`probe: ...`); the key itself is never logged. On the tested TRV (firmware v1.5.2) the
characteristic exists but holds a single byte `00`, not a 16-byte key: no key is set, and the advertisements are
unencrypted.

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
| Boost | Climate preset *Boost* starts it, preset *None* ends it |
| Calibrate | `calibrate_button` |
| Set clock | `time_id`, `time_sync_button` |

The C++ class also has methods for override, valve position, external temperature and the TRV's flags. They have
no YAML option and are not tested on the device.

## Compatibility

Shelly BLU TRV (SBTR-001AEU), firmware v1.5.2 on ESPHome 2026.11: pairing and status verified. Firmware v1.0.1 worked on older ESPHome.
