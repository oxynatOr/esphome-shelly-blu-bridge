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

| Check | When |
|---|---|
| `esphome config examples/<device>.yaml` | every change |
| `esphome compile examples/<device>.yaml` | every C++ change |
| `tests/bthome/run_tests.ps1` | changes to `bthome_parser.h` |

> [!NOTE]
> Compile from a path **without `#`**. A `#` in the project path breaks the ESP-IDF link step.
> The examples use `source: github://…`; for a local checkout switch to
> `source: { type: local, path: ../components }`.

Adding a device
---------------

A new model needs all four parts, so the README table never promises more than exists:

1. Component in `components/shelly_blu_<model>/`
2. Package in `packages/<model>.yaml`
3. Example in `examples/<model>.yaml`
4. Page in `docs/devices/<model>.md`, plus a row in the README and in [ROADMAP.md](ROADMAP.md)

Status markers in the docs: ✅ confirmed on hardware · 🟡 partly checked · 🧪 untested.

Releases
--------

- Version tags `vX.Y.Z` (semantic versioning). The README should point users at a tag, not at `@main`.
- Every user-visible change goes into [CHANGELOG.md](CHANGELOG.md) under *Unreleased*.

Renaming
--------

Renames go through the tool in `local/tools/rename_project.ps1` (dry run first), never through
search and replace.
