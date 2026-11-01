# How this was built

[← Back to the README](../README.md)

The protocol details come from Shelly's
[public BLE documentation](https://shelly-api-docs.shelly.cloud/docs-ble/) and from observing the
author's own devices: BLE sniffer captures of the BTHome advertisements and of the official app talking
to those devices, and logs of Shelly's own BLE debug app. This repository contains no Shelly
firmware, keys or other proprietary code.

Two findings that matter when using it:
- **Button1:** the device switches to an encrypted GATT profile within ~7-16 ms of a connection, and
  its configuration characteristics are only visible before that. The component therefore starts
  service discovery immediately on connect.
- **Pairing:** devices that support it announce pairing mode in their advertisements (manufacturer
  data, flags bit 4) and refuse connections outside it, so the bridge waits for that flag before it
  connects.
