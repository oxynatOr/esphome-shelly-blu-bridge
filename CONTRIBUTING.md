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
| `test` | host test of `bthome_parser.h` (needs the private capture, see below) | changes to the parser |
| `config` | `esphome config` for every example | every change |
| `compile` | `esphome compile` for `door_window` (ESP32) and `c5_case` (RISC-V) | every C++ change |
| `compile --all-examples` | all examples except `trv` (known not to build) | before a release |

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
- `--without-relation` drops `relation: child` lines from the scratch copy only, for a config written for a
  newer ESPHome than the pinned image. Your YAML stays as it is, but Home Assistant will not show the
  sub-devices as children of the node for that build.
- If Docker Desktop is not running, the script says so; start it and run again.

Adding a device
---------------

A new model needs all four parts, so the README table never promises more than exists:

1. Component in `components/shelly_blu_<model>/`
2. Package in `packages/<model>.yaml`
3. Example in `examples/<model>.yaml`
4. Page in `docs/devices/<model>.md`, plus a row in the README and in [ROADMAP.md](ROADMAP.md)

Status markers in the docs: ✅ confirmed on hardware · 🟡 works in parts or checked by capture analysis only · 🧪 untested · ❌ known not to work.

Releases
--------

- Version tags `vX.Y.Z` (semantic versioning). The README should point users at a tag, not at `@main`.
- Every user-visible change goes into [CHANGELOG.md](CHANGELOG.md) under *Unreleased*.

Renaming
--------

Renames go through the tool in `local/tools/rename_project.ps1` (dry run first), never through
search and replace.
