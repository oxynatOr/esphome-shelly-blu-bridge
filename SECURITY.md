Security policy
===============

[← Back to the README](README.md)

Shelly BLU Bridge is a hobby project and has no formal support, but security reports are welcome.

## Reporting a vulnerability

Please **do not open a public issue** for a security problem. Use GitHub's private reporting instead:
**Security → Report a vulnerability** on this repository.

Include the component and version (or commit), what an attacker needs (BLE range, network access, ...),
and steps to reproduce. You will get an answer as soon as time allows; there is no guaranteed response time.

## What counts

- Flaws that let a device in BLE range read or change keys, passkeys or Wi-Fi data it should not reach.
- Keys, passkeys or credentials written to logs or entities by the component.
- Crashes or memory errors reachable from BLE advertisements or RPC responses.

Out of scope: problems in the Shelly devices' own firmware (report those to the manufacturer), and
weaknesses of the Bluetooth standard itself, such as the Just Works pairing method.

## Posting logs safely

Before you attach a log, capture or YAML to an issue, remove Wi-Fi names and passwords, API and OTA keys,
BTHome bindkeys, passkeys and the full MAC addresses of devices you do not want to publish.
