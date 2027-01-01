Contributing
============

[← Back to the README](README.md)

Shelly BLU Bridge is a hobby project. Small, focused changes with a note on what was tested are
the easiest to review. This page is the short version of how the repository is kept clean.

> [!CAUTION]
> Never commit credentials, Wi-Fi data, encryption keys (bindkeys), provisioning keys, Bluetooth
> captures or logs. If you contribute a capture of a new model, strip all of that first.

Setup
-----

```bash
git config core.hooksPath .githooks      # blocks secrets, captures and private files
git config commit.template .gitmessage   # commit message skeleton
```

Copy `secrets.yaml.example` to `secrets.yaml` next to the example you build. `secrets.yaml` is
ignored by git; keep it that way.

Branches
--------

- `main` always builds. No force-push on `main`.
- Work on short-lived branches: `fix/<topic>`, `feat/<topic>`, `docs/<topic>`.
- Merge by fast-forward or squash, so every commit on `main` is one logical step.

Commits
-------

- One logical change per commit.
- Subject: `<component>: <imperative summary>`, at most 50 characters, no trailing period,
  for example `bridge: Guard BTHome queue with a mutex`.
- Blank line, then the body: what changed and **why**, wrapped at 72 characters.
- A change to device behaviour names the device and firmware it was tested on.
- Add `Co-Authored-By:` for everyone who contributed, including AI assistance.

Before you commit
-----------------

Run the checks in Docker, the same way on every machine:

```bash
docker/check.sh            # test + config + compile   (Windows: docker\check.ps1)
docker/check.sh config     # esphome config for every example, takes seconds
docker/check.sh compile --all-examples
```

| Stage | What it does | When |
|---|---|---|
| `test` | host tests in `tests/host/`: BTHome parser (the Door/Window one needs the private capture, see below), pure helpers, `ProvisioningTask`, `PairingCoordinator`, `ConnectionManager` and the small tasks against fakes | changes to the bridge logic |
| `config` also runs | `tests/legacy/`: the option names of earlier versions must still validate, with a warning | changes to a schema |
| `config` | `esphome config` for every example | every change |
| `compile` | `esphome compile` for `door_window` (ESP32) and `c5_case` (RISC-V) | every C++ change |
| `compile --all-examples` | all examples | before a release |

The ESPHome version is pinned in `docker/compose.yml`; override it with `ESPHOME_VERSION=<x>`.

> [!NOTE]
> Toolchains and build output live in two Docker volumes (`esphome-cache`, `esphome-build`).
> The first compile downloads the toolchains (about 2.5 minutes for two examples in our run),
> later runs take about 12 seconds. `docker/check.sh --clean-cache` removes both volumes.
> Inside the container the project is at `/work`, so a `#` in your host path does no harm.

> [!NOTE]
> The `test` stage decodes a captured Door/Window log that carries a real bindkey, so it is not in
> the repository. Without `local/_logs/Shelly BLU Door Window/sbdw-002c_vectors.txt` the stage is
> reported as skipped. The examples use `source: github://…`; the container rewrites that to the
> local `components/` and uses throwaway secrets, so your checkout is never modified.

Code layout
-----------

Everything shared lives in `components/shelly_blu_bridge/`; the model components (`shelly_blu_ht`, `shelly_blu_door_window`, ...)
only hold what is specific to one device.

| Files | What |
|---|---|
| `shelly_blu_bridge.*`, `bridge_gap.cpp`, `bridge_gatt.cpp` | The bridge component: owns the parts below, dispatches the NimBLE GAP/GATT events to them |
| `nimble_host.*`, `nimble_includes.h` | NimBLE start-up, security and bond-store policy; the one header list NimBLE users include |
| `connection_manager.*` | The one connection: state machine, queue, scan, connect, bonds, timeouts |
| `gatt_client.*` | Characteristic read/write by UUID |
| `rpc_channel.*`, `rpc_frame.h` | The mOS RPC transport and the one-shot `rpc_call` / `wifi_setup` jobs |
| `hci_log_dump.*` | Debug aid: prints ESP-IDF's HCI log (only with `CONFIG_BT_HCI_LOG_DEBUG_EN`, see `docs/debugging.md`) |
| `pairing_coordinator.*` | The global pairing window and the model table |
| `shelly_blu_device.h`, `shelly_blu_link.h` | What the bridge asks of a device, and what a device or task asks of the bridge |
| `shelly_blu_bt_home_device*.{h,cpp}` | The generic device every BTHome model derives from (key, passkeys, announcements, config requests) |
| `shelly_blu_button.*`, `shelly_blu_button_config_*.cpp` | The multiclick family (Button1, Tough, RC4): multiclick, buzzer, time sync |
| `shelly_blu_task.h` | The task interface and the runner |
| `shelly_blu_provisioning_task.*` | Bond, passkey write, key read |
| `shelly_blu_basic_tasks.*` | Factory reset, sample read, locate, device settings |
| `shelly_blu_switch_tasks.*` | Buzzer and beacon switches, time sync |
| `shelly_blu_info_tasks.*` | Multiclick speed and the device info read |
| `shelly_blu_uuids.h`, `base64url.h`, `button_state_cache.h`, `common_format.*`, `bthome_parser.h` | Pure code without ESPHome or NimBLE dependencies; covered by the host tests |
| `common.py`, `shared.py`, `__init__.py` | Python side: schemas and code generation shared by every model |

The YAML side:

| Folder | What it is |
|---|---|
| `boards/` | The hardware: one file per board |
| `packages/base.yaml` | Logging, API, OTA, Wi-Fi and the NimBLE settings |
| `packages/bridge.yaml` | The bridge itself, with one pair button for every device (always required) |
| `packages/<device>.yaml` | One file per device type; include it once per physical device |
| `examples/` | A complete node for each device, and `multi_device.yaml` with several |

Building an example from a local copy
-------------------------------------

```bash
git clone https://github.com/oxynatOr/esphome-shelly-blu-bridge.git
cd esphome-shelly-blu-bridge
```

Copy `secrets.yaml.example` to `secrets.yaml` next to the example you build and fill it in. Pick a file from
[`examples/`](examples/), set the `mac:` and the board line, and flash it:

```bash
esphome run examples/door_window.yaml
```

Building your own node
----------------------

Keep your real node configuration and its `secrets.yaml` in `local/_esphome/` (git-ignored, never
committed) and build the firmware from there, with the same Docker cache:

```bash
docker/build.sh                          # the only YAML in local/_esphome   (Windows: docker\build.ps1)
docker/build.sh --config-only            # validate without compiling
docker/build.sh --upload <ip>            # build, then flash over the air to that address
```

- The result is `local/_esphome/firmware/<node>.factory.bin` (first flash over USB, for example with
  `web.esphome.io`) and `<node>.ota.bin` (update over Wi-Fi, also usable in the ESPHome dashboard).
- The build mirrors the Home Assistant add-on layout: your `components/` appear next to the YAML as
  `custom_components/`, so a node with `source: custom_components` builds exactly this checkout.
  Files it includes, such as `usr/etc/wifi_static.yaml`, and every secret it uses must be next to the
  YAML under `local/_esphome/`.
- `--config-only --dummy-secrets` lists secrets that are still missing, using dummy values in a scratch
  copy. It refuses to build, so no firmware ever carries a dummy.
- If Docker Desktop is not running, the script says so; start it and run again.

Adding a device
---------------

A new model needs all four parts, so the README table never promises more than exists:

1. Component in `components/shelly_blu_<model>/`
2. Package in `packages/<model>.yaml`
3. Example in `examples/<model>.yaml`
4. Page in `docs/devices/<model>.md`, plus a row in both README tables (devices, tested combinations) and in [ROADMAP.md](ROADMAP.md)

Status markers in the docs: ✅ confirmed on hardware · 🟡 works in parts or checked by capture analysis only · 🧪 untested · ❌ known not to work.

Releases
--------

- Version tags `vX.Y.Z` (semantic versioning). Once there is a release, the README should point users at its tag, not at `@main`.
- Every user-visible change goes into [CHANGELOG.md](CHANGELOG.md) under *Unreleased*.
