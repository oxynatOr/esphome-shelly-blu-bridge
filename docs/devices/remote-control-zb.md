# Shelly BLU Remote Control ZB (SBRC-005B)

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

Shelly documentation: [product page](https://www.shelly.com/blogs/documentation/shelly-blu-remote-control-zb) · [Bluetooth API](https://shelly-api-docs.shelly.cloud/docs-ble/Devices/BLU_ZB/blu_remote)

> **Status:** ✅ both buttons (`press`), wheel, channel and magic wand received on a live node (2026-12-19); `hold` is not sent by the tested device · Global pair button: no, use the device's own provisioning button (the pairing flag has never been seen on this model).

Two push buttons, a scroll wheel, a 3-axis "magic wand" orientation and four channels
(not a 4-button pad).

## Configuration

A complete node: [`examples/remote_control_zb.yaml`](../../examples/remote_control_zb.yaml). The package
[`packages/remote_control_zb.yaml`](../../packages/remote_control_zb.yaml) lists all options
(`on_button_N_press`, `on_wheel`, `active_channel`, `rotation_x/y/z`, `battery`).

## Notes

- The device advertises **plaintext BTHome only**, even after provisioning with the official app.
  An `encryption_key` is not needed (and provisioning always reads back an all-zero key; that is
  device behaviour, not a bug).
- The bond is **Just Works**. `ble_passkey` is only used by the provisioning flow and normally not needed; the
  package leaves it at the default.
- Received on a live ESP32-C5 node without any pairing: both buttons (`press`), wheel (left and right),
  channel 0-3, battery and the three wand angles `rotation_x/y/z` (about -180 to +180 degrees, a new
  sample every few seconds, not a continuous stream). Which axis belongs to which movement has not been
  mapped.
- `hold` is listed in Shelly's API docs, but the device did not send it in our tests (bridge and Shelly debug
  app). A press of up to about 3 s is reported as `press`, a longer one sends nothing. The option
  `on_button_N_hold` stays for firmware that does send it.
- Scroll wheel: `steps` is signed (positive = right/clockwise, negative = left/counter-clockwise).
