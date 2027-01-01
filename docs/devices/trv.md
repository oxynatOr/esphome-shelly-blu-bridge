# Shelly BLU TRV V1 and V2 (SBTR-001AEU)

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

Shelly documentation: [product page](https://www.shelly.com/blogs/documentation/shelly-blu-trv) · [Bluetooth API](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/trv)

> **Status:** ✅ pairing, status, BTHome values, target temperature, on/off and boost (set and clear) confirmed on a TRV V1 (firmware v1.5.2); the same on a [V2](#trv-v2), which has to be calibrated before it takes a boost; calibrate and the clock sync are tried on the device. The BTHome advertisements are not encrypted · Global pair button: no, use its own pairing.

## What works

| Function | Status |
|---|---|
| Pairing, target temperature, on/off, boost on and off | ✅ confirmed |
| Temperature, battery, valve position, error messages | ✅ confirmed |
| Calibration, clock sync | ✅ tried on the device |
| Settings: lowest and highest target temperature, temperature offset, display brightness, display flip, child lock | ✅ confirmed |
| The other [settings](#settings): override, boost duration, valve, flags, units, name | 🧪 not tried |
| Schedules | In Home Assistant or on the ESP32, see [Schedules](#schedules). The ones stored in the TRV itself are not supported |
| Firmware update | ❌ use the Shelly app |
| Encrypted advertisements | ❌ not possible with firmware v1.5.2, see [Encryption](#encryption) |

The table is for the TRV V1, firmware v1.5.2, on an ESP32-C5. I have used it at home every day since autumn 2026.

### TRV V2

Tested with firmware v1.5.2, mounted on a valve:

- ✅ Pairing, temperature, battery, error messages, target temperature, on/off and the clock. A target that was set while
  the TRV was out of range was sent when it came back.
- ✅ Calibration with the button in Home Assistant: `errors` went from `not_calibrated` to `none`.
- ✅ Boost on and off, **after the calibration**. Before it, the TRV refused every boost
  (`"code":-102,"message":"Error"`). If you see that, look at `errors` and calibrate first.
- 🧪 How well it regulates a room over a longer time is not evaluated yet. A
  [test report](https://github.com/oxynatOr/esphome-shelly-blu-bridge/issues/new?template=test_report.yml) is welcome.

## Features

- Direct BLE connection to the TRV (no cloud, no gateway)
- Climate entity in Home Assistant (set temperature, on/off, boost)
- Battery, valve position, and temperature sensors
- What the TRV reports as wrong (not calibrated, back cover open, battery low, external temperature missing), as text
  and as a problem sensor; a button to start the calibration
- The TRV's own settings as entities: display, temperature limits and offset, override and boost defaults, flags, child lock
- The TRV's clock is set from the ESP (it starts at 00:00 after every restart, and its schedules need the time)
- Passive BTHome broadcast reception (no connection needed for temp/battery updates)
- One-button pairing from Home Assistant
- On-demand BLE connections (preserves TRV battery life). The TRV sends every 8 to 9 seconds and the bridge connects when
  it hears it, so a change usually takes up to about 10 seconds to arrive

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

Pairing: press *Start Pairing*, then press the TRV's button once (pairing mode, 30 s). Holding the button for more
than 30 seconds is the factory reset. The bridge tries for two minutes and shows the time left in the log; after that
the TRV is unpaired and *Start Pairing* has to be pressed again. Commands for a TRV that is not paired are ignored. A complete node: [`examples/trv.yaml`](../../examples/trv.yaml).

Optional entities of `shelly_blu_trv:` (see `packages/trv.yaml` for all of them in use):

| Key | What it is |
|-----|------------|
| `status_interval` | how often the bridge connects to read the status (valve position, errors, clock); default `5min`, at least `30s`. Every connection costs battery |
| `problem_status_interval` | the same while the TRV reports an error, default `1min`, at least `15s`. The errors are only in the status, not in the BTHome packets |
| `connect_retry_time` | default `8s`, `1s` to `30s`, `0s` = off. The bridge connects when it hears the TRV; if that attempt (2 s) comes too late, it tries on for this long, which covers the next time the TRV sends. Longer than `8s` rarely helps. In this time the bridge does not hear other devices, button presses can be lost; with `0s` it listens again at once, but commands can take longer to arrive |
| `errors` | text sensor: `none`, or `not_calibrated`, `not_mounted`, `battery_low`, `ext_temp_missing` |
| `problem` | binary sensor, on while any of those is reported |
| `calibrate_button` | starts the calibration (up to 10 s; the status is read again afterwards) |
| `time_id` | a `time:` component (`packages/time.yaml`): the TRV's clock is set from it after the bridge started and then daily |
| `time_sync_button` | sets the clock now (needs `time_id`) |
| settings (see [Settings](#settings)) | numbers, switches, a select and a text for the TRV's own configuration |
| `probe_encryption_button` | diagnostic, see below |
| `passkey`, `set_passkey_button` | a PIN on the TRV (6 digits), see [Encryption](#encryption) |

## Settings

Optional entities, all in Home Assistant's "Configuration" category. The bridge connects once after the first status
to read them (`Trv.GetConfig`, `Temperature.GetConfig`, `Sys.GetConfig`, only the ones an entity needs) and again after
every change. An entity shows what the TRV reports, not what you asked for: a refused write leaves the old value.
Names and ranges are from the [Shelly documentation](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/trv).

| Key | Kind | Range | Written with |
|-----|------|-------|--------------|
| `min_target_temperature` | number °C | 4 – 29.5, step 0.5 | `Trv.SetConfig` |
| `max_target_temperature` | number °C | 4.5 – 30, step 0.5 | `Trv.SetConfig` |
| `temperature_offset` | number °C | -12.5 – 12.5, step 0.1 | `Temperature.SetConfig` |
| `max_compensation` | number °C | 0 – 5, step 0.5 | `Trv.SetConfig` |
| `min_valve_position` | number % | 0 – 99 | `Trv.SetConfig` |
| `override_enable` | switch | | `Trv.SetConfig` |
| `default_override_temperature` | number °C | 4 – 30, step 0.5 | `Trv.SetConfig` |
| `default_override_duration` | number min | 1 – 1440 | `Trv.SetConfig` |
| `default_boost_duration` | number min | 1 – 1440 | `Trv.SetConfig` |
| `display_brightness` | number | 1 – 7 | `Sys.SetConfig` (`ui`) |
| `display_flip` | switch | | `Sys.SetConfig` (`ui`) |
| `temperature_units` | select | `C`, `F` | `Sys.SetConfig` (`ui`) |
| `child_lock` | switch | | `Sys.SetConfig` (`ui`) |
| `floor_heating`, `accel`, `auto_calibrate`, `anticlog`, `power_save`, `silent_mode` | switches | | `Trv.SetConfig` (`flags`) |
| `device_name` | text | up to 32 characters | `Sys.SetConfig` (`device`) |

Notes: the TRV counts durations in seconds; the entities use minutes. The documentation gives no range for the
default override and boost durations: 1 – 1440 minutes and 4 – 30 °C for the override target are this component's
limits. The TRV's "no limit" for the override duration (the largest 32-bit number) shows as unknown.
`min_valve_position` and the flags can also be set by the C++ methods; the entities use the same RPC.

**Status** (ESPHome 2026.12.2, ESP32-C5): writing and reading back `min_target_temperature`, `max_target_temperature`,
`temperature_offset`, `display_brightness`, `display_flip` and `child_lock` confirmed on a TRV. The other settings are
not tried yet. If an entity stays unknown, the TRV's answer does not have that field in the form the documentation
describes (a failed read logs `settings: ... failed`).

**Left out:** the schedules stored in the TRV (`Trv.AddScheduleRule` and friends: the documentation contradicts itself on whether the cron
timespec has a seconds field) and the firmware update (no RPC; the Shelly apps do it over an encrypted OTA).

## Schedules

| Where the schedule runs | How | State |
|---|---|---|
| Home Assistant | Automation that sets the climate entity | works |
| ESP32 (the bridge) | ESPHome's [`on_time`](https://esphome.io/components/time/#on-time-trigger), see below | builds, not tried on a TRV |
| The TRV itself | Up to 10 rules, `Trv.AddScheduleRule` | not supported by the bridge |

On the ESP32, in the node of [`examples/trv.yaml`](../../examples/trv.yaml):

```yaml
substitutions:
  timezone: Europe/Berlin          # the default is UTC

shelly_blu_trv:
  - id: !extend living_room_trv
    climate:
      id: living_room_heating

time:
  - id: !extend sntp_time
    on_time:
      - cron: "0 0 7 * * MON-FRI"  # seconds first
        then:
          - climate.control:
              id: living_room_heating
              target_temperature: 21
```

The ESP32 needs the correct time and a connection to the TRV. A time that passes while it is off or restarting is skipped.

## Encryption

**The TRV's BTHome advertisements cannot be encrypted with firmware v1.5.2** (as far as tested): anyone in range can
read temperature, target temperature and battery. The connection is another matter: it is bonded and encrypted, every
control characteristic is "write bonded", and with a passkey nobody can pair without the PIN.

This looks like a limitation of the TRV's firmware, not of the bridge: the TRV acknowledges the passkey but never
makes a key. Paired with a Shelly BLU Gateway Gen3 (1.7.5) it is no different: the gateway holds no key for it and its
web page has no encryption setting.

The TRV has the characteristics of the other BLU devices, although its page in the Shelly documentation does not list
them (44 characteristics read from the device):

| Handle | Characteristic | Access | What it is |
|--------|----------------|--------|------------|
| 69 | `0ffb7104-860c-49ae-8989-1f946d5f6c03` | read, write | passkey |
| 67 | `eb0fb41b-af4b-4724-a6f9-974f55aba81a` | read | encryption key, a single byte `00` |
| 23 | `b0a7e40f-2b87-49db-801c-eb3686a24bdb` | write | factory reset |

For BLU devices in general, Shelly documents
([encryption](https://shelly-api-docs.shelly.cloud/docs-ble/encryption/),
[common features](https://shelly-api-docs.shelly.cloud/docs-ble/common/)) that writing a 6-digit passkey switches
encryption on. On the TRV the write is acknowledged and reads back, and a new pairing then asks for the PIN, but the
key characteristic stays at `00` and the advertisements stay unencrypted. Tried: the first write, the same value again,
after a restart of the TRV (batteries), after a pairing with the PIN, and a first write right after a factory reset. A later firmware may differ.
A [forum thread](https://shelly-forum.com/thread/28643-trv-verschluesseln/) (February 2025, unanswered) lists a TRV with
firmware v1.1.3 that had the key characteristic but no passkey characteristic.

**Setting the PIN** (optional): put `passkey: !secret trv_passkey` and `set_passkey_button:` into the TRV's block, pair,
press the button once. The log answers with `passkey: ...`. Keep `passkey` in the YAML afterwards: without it the bridge
cannot pair again. To remove the PIN, factory-reset the TRV (hold its button for more than 30 seconds) and pair again.

`probe_encryption_button` asks the paired TRV for the key characteristic again (for a newer firmware); the key itself
is never logged.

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

The C++ class also has methods for override, valve position and external temperature. They have no YAML option and
are not tested on the device. The TRV's flags and further configuration are the [Settings](#settings).

## Compatibility

Firmware v1.5.2 on a TRV V1 and a [V2](#trv-v2), ESPHome 2026.12.3. Firmware v1.0.1 worked on older ESPHome.
