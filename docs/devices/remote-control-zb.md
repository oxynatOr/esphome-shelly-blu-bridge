# Shelly BLU Remote Control ZB (SBRC-005B)

[← Back to the README](../../README.md) · [All devices](../../README.md#supported-devices)

> **Status:** 🟡 buttons and wheel work · Global pair button: no, use the device's own provisioning button (the pairing flag has never been seen on this model).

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
- The bond is **Just Works**. The `ble_passkey` from the example is only used by the provisioning flow.
- Scroll wheel: `steps` is signed (positive = right/clockwise, negative = left/counter-clockwise).
