Changelog
=========

All notable changes to this project. Format follows [Keep a Changelog](https://keepachangelog.com/);
versions follow [semantic versioning](https://semver.org/).

0.3.0 - 2027-01-01
------------------

Needs ESPHome 2026.11.3 or newer. Tested on an ESP32-C5 with ESPHome 2026.12.3.

### Highlights

- **The bridge listens during a connection.** It now hears button presses while it talks to a TRV or changes a setting. A
  gap remains while the connection is set up.
- **Three new devices:** Door/Window Outdoor ZB, Door/Window Mini ZB and Motion ZB.
- **TRV:** commands arrive faster, its settings are entities in Home Assistant, refused commands are reported, and its clock
  is set correctly. First tests with the TRV V2.
- **Easier start:** copy one YAML, no clone needed. New pages for troubleshooting and for the factory reset of every device.

Several of these points come from your feedback. What became of it, and what is being worked on now, is in the
[roadmap](ROADMAP.md).

### Upgrading from 0.2.0

- **The bindkey no longer appears in the log after pairing.** To see it, for Home Assistant's BTHome integration or as a
  backup, add `bindkey_log_button` to the device in your YAML, install, and press the button. The key is stored in flash
  as before, so a paired device does not have to be paired again. See `docs/encryption.md`.
- **Button Tough 1: the package no longer has the "Factory Reset" button switched on**, as in the other packages: one
  click by mistake erased the pairing. If you use it, add `factory_reset_button` to the device in your YAML.

### Added

- `shelly_blu_door_window_zb` for the Shelly BLU Door/Window Outdoor ZB (SBDW-302C): contact, tilt angle, battery, button,
  encrypted advertisements, pairing with key read-back, beacon mode, and the settings `angle_threshold` and
  `zigbee_switch`. Built from a capture of the official app with firmware 1.2.19;
  pairing, encrypted advertisements, contact, tilt angle, button and `angle_threshold` confirmed on hardware.
- Shelly BLU Door/Window Mini ZB (SBDW-203C): `shelly_blu_door_window_zb` with `model: SBDW-203C`. Adds `light_level` (dark,
  twilight, bright), `dark_threshold` and `bright_threshold`. Built from an app log with firmware 1.2.22, confirmed on
  hardware.
- `shelly_blu_motion` for the Shelly BLU Motion ZB (SBMO-103Z): motion, light level (dark, twilight, bright), battery,
  button, encrypted advertisements, pairing with key read-back, beacon mode, and the settings of the device as entities
  (`hold_time`, `motion_sensitivity`, `led_level`, `dark_threshold`, `bright_threshold`, `zigbee_switch`). Built from a
  capture of the official app with firmware 1.2.20 and the Shelly documentation;
  pairing, encrypted advertisements, motion, settings and beacon mode confirmed on hardware.
- BTHome parser: motion (`0x21`) and light level (`0x64`).
- TRV settings as optional YAML entities (Home Assistant "Configuration"), as in the web page of the BLU Gateway:
  `min_target_temperature`, `max_target_temperature`, `temperature_offset`, `max_compensation`, `min_valve_position`,
  `override_enable`, `default_override_temperature`, `default_override_duration`, `default_boost_duration`,
  `display_brightness`, `display_flip`, `temperature_units`, `child_lock`, the flags `floor_heating`, `accel`,
  `auto_calibrate`, `anticlog`, `power_save`, `silent_mode`, and `device_name`. The bridge reads them once after the
  first status and again after every change; an entity shows what the TRV reports. `packages/trv.yaml` has them.
  Confirmed on a TRV, writing and reading back: `min_target_temperature`, `max_target_temperature`,
  `temperature_offset`, `display_brightness`, `display_flip`, `child_lock`. The rest follows the Shelly documentation
  and is not tried.
- The TRV example is part of the default Docker compile check.
- Quick start without cloning the repository: `examples/quick_start.yaml` loads the components and packages of a release
  from GitHub.
- `docs/factory-reset.md`: how to set each device back to its factory state, and what to do to pair it again.
- README: shorter and restructured, with a table of tested boards and devices. The device pages link to Shelly's product
  and Bluetooth documentation. `docs/how-it-works.md`: Bluetooth proxies, and when the bridge is needed permanently. TRV
  page: what works at a glance.
- README: a column that shows which devices encrypt their advertisements. The Button1 pages now recommend pairing, which
  turns encryption on; before, they only said that pairing is not needed.
- An issue form for test reports.
- TRV V2: pairing, values, target temperature and on/off confirmed on a V2 that was not mounted on a valve. It refused a
  boost; calibration is not tried. See `docs/devices/trv.md`.
- `docs/troubleshooting.md`: what to do when pairing fails or values are missing. `docs/pairing.md` says how to find the MAC
  address and how to put each device into pairing mode. README: how to update to a new version.
- `docs/multi-device.md`: how to raise the limit of 10 paired devices.

### Changed

- README: shorter and in a new order. One table for the devices and one for everything that was tested (boards, firmware,
  daily use). The explanations moved to `docs/how-it-works.md`, the repository layout and the local build to
  `CONTRIBUTING.md`, and Shelly's links to the device pages. A drawing shows the setup with a bridge and
  Bluetooth proxies, and `docs/how-it-works.md` explains how to add them.
- The documentation tells the TRV V1 and V2 (both SBTR-001AEU) apart. The component for both is `shelly_blu_trv`.
- The bridge listens to the other devices again while a connection is open (pairing, settings, TRV commands), from
  500 ms after the connection is ready. While it is being set up there is still no scan.
- TRV: the bridge connects when it hears the TRV, instead of trying blindly until the TRV sends. It listens to the other
  devices in the meantime. An attempt that misses the TRV ends after 2 s; a second one of 8 s (`connect_retry_time`) follows
  and covers the TRV's next advertisements. Only then does the bridge scan again and wait until it hears the TRV.
  Commands that wait longer than 60 s are reported in the log.
- TRV: commands that are waiting are sent on the open connection, one after the other, and the state is read back once
  after the last one. Before, every command had its own connection.
- The log no longer shows the content of an RPC message that contains the device's location (coordinates), only its
  length, on every log level.
- The Docker checks and node builds use ESPHome 2026.12.3 (was 2026.12.0). Firmware built with 2026.12.0 can fail to
  join a WPA2/WPA3 mixed network, for example on a FRITZ!Box; the README warns about that version.
- A device whose `ble_passkey` equals the passkey it inherits (from the bridge, or the default 123456) is rejected
  when the YAML is validated, as it already was when both stood in the same block. Give it a `passkey` of its own.
- TRV: while pairing, the log shows the same framed request as for the other devices, with the time left, and repeats it
  every 10 s.
- TRV: commands for a TRV that is not paired are ignored with a warning; they used to start a pairing.
- `packages/base.yaml`: removed `CONFIG_BT_NIMBLE_SM_BONDING` and `CONFIG_BT_NIMBLE_SM_MITM`. ESP-IDF has no such options,
  so they had no effect; the bridge sets bonding and MITM in its code, as before.

### Fixed

- The bridge asks ESPHome for AES-CCM itself. Without `packages/base.yaml` (or its `CONFIG_MBEDTLS_CCM_C` line) recent
  ESPHome versions leave it out, and encrypted advertisements could not be decrypted.
- RC Button 4: when pairing fails, the hint in the log says to hold two buttons, as the remote needs since firmware 1.0.22.
- Reading a characteristic by UUID right after writing another one could return the values shifted by one, so a changed
  setting was reported as not taken and others showed wrong numbers. The read now waits until the search for the written
  characteristic has ended.
- `on_pairing_success` / `on_pairing_failed`, the entities of the device info, multiclick, buzzer, beacon and BTHome
  sample, and the writes to flash after pairing now always run in the main loop. They ran in the Bluetooth task, where
  an automation that switched a light could crash the node.
- The bridge no longer stops connecting and scanning until a restart when a device drops the link at the moment the
  bridge does. A disconnect that never completes is noticed after 10 s and cleared up.
- Button Tough 1 with `dynamic_key_rotation`: the bridge remembers the PIN the rotation wrote last, not the one from
  the YAML, so the button can be paired again when the bond is lost. A button rotated with an earlier version needs
  a factory reset for that, once.
- Button Tough 1: an all-zero key (encryption not active yet) is read again instead of being stored as the key.
- Security: no passkey is logged above VERBOSE any more. The Door/Window, the H&T and the Button Tough 1 (also its
  rotated ones), and a failed key read on every model, still wrote them at DEBUG or WARN.
- The packages for the RC Button 4, the Wall Switch 4 and the Remote Control ZB set `passkey: 123456` and so ignored
  the `passkey` of the bridge. They inherit it now; it is written the next time the device is provisioned.
- Factory reset: the bridge forgets the passkey of a device only once the device has confirmed the reset, and no
  longer reports "done" when the connection ended before that.
- A command that a device refuses is no longer taken for a success. The TRV reports a refusal inside a normal answer
  (`"result":{"code":-102,"message":"Error"}`), seen with a boost on a TRV V2. The log now shows a warning with that
  answer, and commands that are waiting are still sent on the same connection.
- TRV: a failed status read is repeated after a minute at the latest, not at once, which drained the batteries.
- TRV: a pairing that does not succeed ends after two minutes instead of connecting again and again.
- TRV: the command queue is only used in the main loop, keeps the last of several values for the same setting and
  holds at most 16 commands. Starting the pairing no longer removes the bond of another device that is connected.
- TRV: the clock is set to the time at which the command is sent. It was the time at which the command was queued, so the
  TRV's clock was late by as long as the command had waited for the TRV.
- Docs: the HCI log contains the Wi-Fi password that `wifi_setup` sends.

### Not included

- TRV schedules (`Trv.*ScheduleRule`): the documentation contradicts itself on the cron format (with or without
  seconds), so they are left out for now.
- TRV firmware update: there is no RPC for it, the Shelly apps do it over an encrypted OTA.

0.2.0 - 2026-12-19
------------------

Needs ESPHome 2026.11.3 or newer. All supported device models were tested on an ESP32-C5 for this release.

### Added

- Board files `esp32-c3-devkit` and `esp32-s3-devkit`. The ESP32, ESP32-S3, ESP32-C3 and ESP32-C6 were tried with an
  H&T ZB (pairing, key read-back, device info); the ESP32-C5 remains the board all devices were tested on.
- TRV: `passkey` and `set_passkey_button` set a PIN on the TRV, which a new pairing then asks for. It does not
  encrypt the advertisements: with firmware v1.5.2 they stay unencrypted.

### Changed

- The Docker checks and node builds use ESPHome 2026.12.0 (was 2026.10.0). The packages no longer validate with
  2026.10, and the `--without-relation` option of the node build is gone.

### Fixed

- The component compiles with ESPHome 2026.12.0 (ESP-IDF 6.1): encrypted advertisements are decrypted through
  PSA Crypto (no public `mbedtls/ccm.h` any more), the device info is parsed with ESPHome's `json` component
  (no built-in cJSON any more), and the HCI log debugging aid matches the new C library.
- Security: a device with a key no longer accepts unencrypted advertisements, which anyone in range could fake.
  After a factory reset such a device has to be paired again (pairing itself still works with the old key stored).
- The "press the button" banners, reminders and results name the device they are about. Button Tough 1 with key
  rotation no longer keeps asking for a press while it rotates the key.
- The 200 ms pause after the notification subscription no longer blocks the NimBLE host task.
- No uninitialised connection data is read when a GAP event arrives for a connection that is already gone.
- The BTHome raw object (`0x54`, sent by the TRV) is skipped by its length. Its bytes were read as measurements
  and could show a wrong battery value.
- No deprecation warning for the entity name with ESPHome 2026.11 and newer.

0.1.0 - 2026-12-10
------------------

First public release.

### Added

- TRV: `errors` (text) and `problem` (binary) sensors from the status, a `calibrate_button`, the TRV's clock set from the ESP
  (`time_id`, `time_sync_button`; `Sys.SetTime` after the bridge started, then daily) and a diagnostic
  `probe_encryption_button` that asks whether the TRV has the encryption key characteristic of the other BLU devices.
  `status_interval` (default 5 min) and `problem_status_interval` (default 1 min, used while the TRV reports an error)
  set how often the bridge reads the TRV's status; the errors are only in the status.
- TRV: the climate preset *None* clears a boost and the preset follows the status (`boost` object). Fixed: after a command
  the status refresh was cut off by the disconnect 100 ms later, so Home Assistant did not see the new state.
  `show_message` is cut at 4 characters (the display's width), not 10.
- `shelly_blu_bridge.scan`: listens for Shelly devices for a while and lists them (address, model, signal, pairing mode,
  configured). `packages/rpc_tools.yaml` has a button *Scan for Shelly devices* and a text sensor *Shelly scan result* for it.
- A debugging aid for Bluetooth problems: with `CONFIG_BT_HCI_LOG_DEBUG_EN` the bridge prints the recorded HCI traffic
  after every RPC job, and `tools/hcilog_to_btsnoop.py` turns it into a btsnoop file for Wireshark. See
  `docs/debugging.md` and `examples/debug_hci_log.yaml`.

### Changed

- `rpc_call` / `wifi_setup` connect with the public own address instead of a static random one (what a PC does).
- A configuration that uses `shelly_blu_bridge.rpc_call` or `shelly_blu_bridge.wifi_setup` is built with a NimBLE that has
  a GATT server (`CONFIG_BT_NIMBLE_ROLE_PERIPHERAL`), switched on by the component itself; without such an action nothing
  changes. The Bulb Gen3 asks the bridge for the ATT MTU right after the connect and refuses every access until that is
  answered, and a NimBLE without GATT server drops the request silently. The bridge now also waits up to 4 s for such a
  request before it asks for the MTU itself.

### Fixed

- Review fixes (buttons). Button1, RC Button 4, Wall Switch 4 and Remote Control ZB no longer drop a frame that has no
  packet id as a repeat. Factory reset, BTHome sample read and device info refuse to start while another task runs
  (factory reset used to forget the remembered passkey first).
- Review fixes (device info). A failed read of the mode flags or the status no longer stalls the Button1 info task
  until the watchdog, and the log no longer shows any part of the BTHome key.
- Review fixes. RPC: the calls still pending when a link drops are failed on the ESPHome thread (the NimBLE task used to
  walk the list), a callback that sends a new call can no longer upset the timeout loop, an RPC answer is a failure only
  when its top-level `error` comes before any `result`, and an announced response above 16 KiB (or an empty read) ends
  the read instead of growing the buffer. Pairing window: unknown devices and the claimed device are handed over
  without data races. Connection: the encryption timer of a dead link no longer acts on the next one, the 200 ms pauses
  no longer block the NimBLE host task, `connect_()` leaves the scan alone when it does not connect, and error codes use
  the `BLE_HS_E*` names. GATT: a read or write that cannot start ends the operation instead of blocking all later ones.
  BTHome: service data counts only with the 0xFCD2 UUID, a frame without a packet id is never dropped as a repeat,
  and a stale key still opens the press gate on the Door/Window and the H&T. TRV: no "0 %" valve value before the first
  status, `show_message` and flags are JSON-escaped. Passkeys are no longer logged above VERBOSE. The pre-commit hook
  handles paths with spaces.
- `packages/base.yaml`: OTA uses `encryption: key: !secret ota_encryption_key` instead of `password: !secret ota_password`.
  Replace `ota_password` in your secrets.yaml with `ota_encryption_key` (base64, 32 bytes, generate it like the API key).
- The `devices:` entries of every package now carry `relation: child`. A current ESPHome rejects them without it
  ("'relation' is a required option for [devices]"). The pinned Docker image does not know the option yet, so
  `docker/run-checks.sh` drops it in its own copy.

- Provisioning a model that never encrypts (Remote Control ZB, SBRC-005B) ends as a success after the first all-zero key
  read: `prov: DONE  (this model has no key)`. It used to retry five times and then abort.
- Provisioning with a device button no longer hangs when the device never shows up: the scan is restarted after
  `Bond deleted`, the bond is retried once when the device refuses it while advertising pairing mode (Door/Window and
  Wall Switch 4 do that on every first attempt), a gate model (RC Button 4, Remote Control ZB) connects as soon as
  the pairing flag shows (not at the first button activity, which is ten seconds too early), and a connect that times
  out is retried once, then reported.

- Button Tough 1: provisioning waits for the pairing flag like the Door/Window (it holds a bond only while it advertises
  pairing mode), so its three-way pairing cascade is no longer spent before the device is ready. With
  `dynamic_key_rotation` a link that ends with a supervision timeout instead of a status 19 after a rotation passkey now
  carries on with the reconnect instead of standing still. The buzzer level button announces what it does.

- Locate, factory reset and BTHome sample on the H&T and the Wall Switch 4 wait for the device to advertise (as the offsets
  and the info read do) instead of connecting at once, which ran into the connect timeout and left the task "running". A
  config task whose connect attempt times out is retried once and then ends with a message.

- A config task (info read, sample, locate, ...) that keeps its link without ever finishing is given up after 45 s, and
  the link is dropped. Before, the connection stayed open for ever, the bridge stopped scanning and every other device
  went silent (the H&T went stale, a provisioning run never saw its pairing flag).
- Remote Control ZB: `device_info_button` says it is not supported. The read is made for the Button1 family and returned
  nonsense on this model and then never ended.

- RC Button 4: the device info read gives the firmware, multiclick speed and mode flags and skips the JWT, BTHome key and
  bootloader MAC, which sit at other handles on this model (it returned the start of a token as the "bootloader MAC").

- `shelly_blu_trv` builds on ESPHome 2026.10 and 2026.11 again: `ClimateTraits::set_supports_current_temperature()` is gone
  (now `add_feature_flags(CLIMATE_SUPPORTS_CURRENT_TEMPERATURE)`) and our `str_sprintf` collided with ESPHome's. The
  TRV is compiled with the other examples now. Not run on hardware since the port.

### Changed (YAML option names)

The option names are harmonised across the models. **The old names still work**: each one is renamed on load and the
log says so with a warning. They are removed in a later release, so change them when you next touch the YAML.

| Before | Now | Models |
|---|---|---|
| `read_button` | `device_info_button` | Door/Window, H&T, RC Button 4, Remote Control ZB, Wall Switch 4, Button Tough 1 |
| `on_button_press` | `on_press` | Door/Window, H&T (single-button models name their events like the Button1) |
| `on_button_hold` | `on_hold` | Door/Window, H&T |
| `multiclick_speed_sensor` | `multiclick_speed` | Button Tough 1 (the two were aliases; setting both silently dropped one) |
| `name:` on the device itself | delete it | every device (it never did anything) |
| `multiclick_button` (cycles the speed) | `multiclick_select` (picks the speed) | Button1, Button Tough 1; still works, with a warning |

Unchanged on purpose: `on_button_<n>_<event>` on the multi-button models (RC Button 4, Remote Control ZB, Wall Switch 4),
and no `bindkey_log_button` on the Remote Control ZB (it never advertises encrypted BTHome, so there is no key to log).
Entity ids in Home Assistant come from the entity names, not from these option names, and do not change.

### Added (options)

- `ble_passkey` on `shelly_blu_button1` and `shelly_blu_button_tough_1`, as on the other models: the PIN the device bonds with
  right now, for a device reset by hand or a passkey set through the Shelly app. It is checked against `passkey` like on the
  other models.

### Changed (internal)

- The bridge is split into parts with their own state and a narrow interface: `PairingCoordinator`, `RpcChannel`,
  `GattClient`, `ConnectionManager`, `NimbleHost`. The models derive from one generic `ShellyBluBtHomeDevice`; provisioning,
  device info, beacon, buzzer, time sync, locate, factory reset and sample read are tasks.
- Host tests (`tests/host/`: the pure helpers, `ProvisioningTask` against a fake link and fake timers, `PairingCoordinator`)
  and a CI workflow (`.github/workflows/ci.yml`: host tests, `esphome config` for every example, compile of
  `door_window` and `c5_case`). `docker/check.ps1 test` runs the tests.

### Added (devices)

- `shelly_blu_wall_switch_4` for the Shelly BLU Wall Switch 4 (SBBT-104CEU, model id 0x15): four buttons, battery, encrypted
  advertisements, provisioning through the shared button flow (factory BLE passkey 91797), encrypting every step after the bond. Decoded from a real onboarding
  capture; pairing, provisioning, key read-back, `read_button` and the button events confirmed on hardware.

- `shelly_blu_ht` for the Shelly BLU H&T ZB (SBHT-203C): temperature, humidity, battery, button, encrypted advertisements.
  Decoded from a real onboarding capture; not yet run on hardware. The BTHome parser now reads humidity (`0x2E`, `0x03`),
  a plain `temperature` field and the 3-byte firmware object `0xF2`.

- `shelly_blu_ht`: `temperature_offset`, `humidity_offset` and `read_offsets_button` for the measurement offsets stored in the
  device. Generic `DEVICE_SETTINGS` config phase in the shared button base, so a model can run its own GATT session behind the
  existing press gate. Confirmed on hardware.

- `packages/diagnostics.yaml` (optional): Wi-Fi signal, IP/SSID/BSSID, uptime, free heap and largest free block, loop time,
  reset reason, status and a restart button, all as diagnostic entities. Not yet validated.

### Added (availability)

- `shelly_blu_ht`: `timeout` (default 5 min) and `connectivity`. Without any frame for that long the temperature, humidity and
  battery are published as unknown, and the connectivity sensor goes off. Not yet run on hardware.

### Changed

- `shelly_blu_ht`: `read_button` (Read Device Info) reads by UUID instead of the button family's fixed GATT handles, which
  are different on the H&T (the "BTHome key" it used to log was a characteristic declaration). It logs firmware, bootloader
  MAC, device time, the mode flag and whether the key on the device matches the stored one (never the key itself), fills
  `firmware_version` and refreshes both offsets. New bridge helper `gatt_read_uuid16/128` (one ATT Read By Type request,
  no discovery).

- `boards/esp32-c5-case.yaml`: two more Pair LED effects, `Pairing Double Flash` and `Pairing Neon Sawtooth` (selectable
  through `pair_effect`). `Pairing Failed` now switches the LED off itself after five seconds instead of through a `delay` in
  `on_pairing_failed`, which also cut short a pairing run started again in the meantime. Compiled for `c5_case`; not yet run
  on hardware.

- **Packages:** every device package (`door_window`, `button1`, `button_tough_1`, `ht`, `rc_button_4`, `wall_switch_4`,
  `remote_control_zb`, `trv`) now registers its device as a sub-device `${slug}_device` named `${name}` and sets `device_id`
  on all of its entities, so Home Assistant shows one device per Shelly device. The entity names lost the `${name}` prefix
  (the device name takes its place). **Breaking for existing nodes:** the entities get new names and IDs in Home Assistant;
  the old ones stay behind as unavailable. Not yet run on hardware or against Home Assistant.
  The sub-device also gets an area: `area:` in a package's `vars:` (the id of an entry under `esphome: areas:`), or one
  `substitutions: area:` for all devices. The default is the area "Shelly BLU", declared by `packages/base.yaml`.

- `boards/esp32-c5-case.yaml`, `boards/esp32-c5-devkitc1.yaml`: `channel_colors: GRB` instead of the deprecated `rgb_order`,
  and without the `platformio_options` the native ESP-IDF build ignores (`flash_size` stays under `esp32:`).

### Fixed (provisioning)

- The simple GATT helper (`gatt_write_char` / `gatt_read_char`) no longer starts an operation while the discovery of the previous
  one is still finishing. Before, that discovery's end-of-procedure event was taken for the new operation's "characteristic
  not found", so a second operation in one connection failed. Single-operation flows are unaffected.

- Provisioning a device that is in pairing mode already (flag seen moments ago) connects at once instead of waiting for the
  next flagged advertisement, which a device that sends the flag only briefly never delivers.
- `shelly_blu_ht` does not wait for the pairing-mode flag and encrypts every provisioning step, the passkey write included.

### Changed (threading)

- The NimBLE task now only parses an advertisement and queues it (every advertisement of a configured device, bare ones
  collapsed); the pairing-mode flags, the BTHome frame and the decision to connect run in `loop()`, and the loop is
  woken on every enqueue. Before, `on_shelly_adv_flags()`, `needs_connection()` and `request_connection()` ran in the
  NimBLE task (measured: over 370 calls in 23 minutes).
- The connection queue and the announcement ring are guarded by a mutex, and the provisioning status is published
  from `loop()` (`publish_state()` is not thread-safe). The connect/disconnect handling stays in the NimBLE task so the
  start of a connection keeps its timing.

### Added (diagnostics, off by default)

- Bridge option `thread_checks: true`: counts calls that run outside the main task (the NimBLE task) and measures
  how long a BTHome advertisement waits between that task and `loop()`, with the loop woken on every enqueue.
  A summary is logged every 60 s (tag `shelly_blu_thr`). It is step S0 of the thread-safety work and changes
  nothing when off. It also reports how long the bridge's own `loop()` runs and the gaps between two calls,
  and for every run over 8 ms which section took the time. Measured: those runs are the connection start
  (`request_connection`, 14–16 ms), once per connection; an advertisement queued meanwhile waits that long.

### Changed (entities)

- The provisioning status sensor of every device starts as `Idle`, and the Door/Window `MIC Failures` sensor
  starts at `0`. Before, Home Assistant showed "unknown" for both until something happened.

### Added (bindkey)

- `bindkey_log_button` (optional on Door/Window, Button1, Button Tough 1 and RC Button 4): writes the stored
  encryption key to the log on a button press, with its source (flash or YAML). No connection to the device.

### Added (diagnostics)

- Every device now reports at boot and whenever a client connects (`dump_config`): the MAC, whether it has an
  encryption key and where it came from (YAML or flash), where the bond PIN comes from, whether a passkey is
  remembered, and the pairing state. No key or PIN is printed.

### Documentation

- Remote Control ZB: buttons, wheel, channel, battery and the magic wand angles were received on a live
  node; `hold` was not seen. It needs no pairing to be received.
- Encryption: a key in the YAML wins over the one in flash, so after pairing a device again the secret has
  to be replaced or the line removed.
- Button Tough 1: found by the global pair button, bonded, passkey written and key read in a real run, so it is now 🟡;
  the pairing-mode flag is confirmed on it. Door/Window: the brightness in a frame is the last measurement,
  and a change showed up after about a minute (one observation).
- Encryption: how the bridge keeps the bindkey, what loses it (full flash erase, replacing the ESP), what to
  copy out after pairing, and how to show the key again. Pairing: the two "press the button" prompts of
  Button1 and Button Tough 1.

### Changed

- `shelly_blu_bridge.cpp` (1,800+ lines) is split by topic into `bridge_connection.cpp`, `bridge_gatt.cpp`,
  `bridge_rpc.cpp`, `bridge_pairing.cpp` and `bridge_gap.cpp`; the Shelly manufacturer-data helpers moved
  to `shelly_mfg.h`. Code was moved, not rewritten.

### Added

- `docker/build.sh` / `docker/build.ps1`: build the firmware of your own node from `local/_esphome/` in
  Docker, using the checkout's components, with the same cache. Produces `factory.bin` and `ota.bin`,
  optionally uploads over the air.

- The bridge now declares `CONFLICTS_WITH` for `esp32_ble`, `esp32_ble_tracker`, `esp32_ble_server`,
  `esp32_ble_beacon`, `esp32_improv`, `bluetooth_proxy` and `ble_client`. They use the Bluedroid host,
  the bridge uses NimBLE, and ESP-IDF allows only one. Before, the combination failed late in the
  build with `esp_gap_ble_api.h: No such file or directory`.
- README: "How the pieces fit together", a status marker (✅🟡🧪❌) and a global-pair-button column for
  every device, and a status line on each device page.

- `docker/check.sh` / `docker/check.ps1`: host test, `esphome config` and `esphome compile` in the
  pinned ESPHome image, with the toolchains and build output cached in Docker volumes.
- `tests/host/bthome/run_tests.sh`, the Linux counterpart of `run_tests.ps1`.

### Fixed

- Reading the key after the passkey write: models that send only while their button is pressed (Button1,
  Button Tough 1, ...) no longer get a blind connect attempt that runs into a 10 s timeout. `PRESS THE BUTTON
  ONCE` appears the moment the 15 s reboot wait is over, and the bridge connects through the advertisement
  the press causes. The Door/Window keeps the timer-driven attempt. The Button Tough 1 dropping the link
  (status 19) after the passkey write is expected and no longer puts the bridge into its error state.
- Pairing a Button1 and other models that send only while their button is pressed: after `Bonded` and
  when the key-read connection finds nothing, the log and the status sensor now say "press the button
  once". Before, the bridge waited silently until the 5-minute watchdog aborted with a misleading
  "closer to the bridge" message, which now says that no press arrived.
- The "hold the button" banner is skipped when the device is already in pairing mode, for example when
  the global pair button finds it first.

- Host test: the MAC is read from the private capture header instead of a placeholder. The MAC is part
  of the AES-CCM nonce, so the placeholder made every encrypted vector fail.
- Bridge: the queues that hand BTHome advertisements and GATT notifications from the NimBLE task
  to `loop()` are now guarded by a mutex and capped (64 and 16 entries). Before, they were
  unguarded `std::deque`s accessed from two tasks.
- Bridge: the RPC read buffer is emptied before the in-flight flag is cleared.
- `base.yaml`: `CONFIG_MBEDTLS_CCM_C` is enabled, otherwise encrypted BTHome decoding fails to link
  on current ESPHome/ESP-IDF.
