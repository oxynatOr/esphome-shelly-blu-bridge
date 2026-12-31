# How it works

[← Back to the README](../README.md)

- **The bridge node** (this component) is an ESP32 that runs its own NimBLE stack. It receives the
  advertisements of the devices you configure and turns them into Home Assistant entities, pairs and
  encrypts devices, writes their settings, and controls devices that need a connection (the TRV).
- **Encryption:** pairing reads the device's bindkey. The bridge uses it for its own entities, and you
  give the same key to Home Assistant's **BTHome** integration (see [Encryption](encryption.md)).
- **Bluetooth proxies (optional):** further ESP32 nodes running ESPHome's `bluetooth_proxy` extend the
  range for Home Assistant's BTHome integration. They are separate nodes.

> [!WARNING]
> **A bridge node is not a Bluetooth proxy.** It receives the Shelly BLU devices in its YAML itself and sends their
> values to Home Assistant, no proxy needed. It does not forward other Bluetooth devices. For those, use a second ESP32
> with `bluetooth_proxy`.
>
> Both on one ESP32 does not work: the bridge uses the NimBLE Bluetooth stack, ESPHome's `bluetooth_proxy`,
> `esp32_ble_tracker` and `ble_client` use Bluedroid, and a firmware can contain only one of them. The configuration
> check rejects the combination.

> [!NOTE]
> **The bridge does not listen while it is setting up a connection.** It connects for pairing, for reading or changing
> settings and for the TRV (commands and status), to one device at a time. Setting one up usually takes one to two
> seconds, with the TRV up to about ten when the first attempt misses it. Shortly after the connection is ready, it
> listens to the others again. What is sent in between is missed: a sensor value arrives with a later advertisement, a
> button press can be lost.

## Do I need the bridge permanently?

| You want to | Bridge needed |
|---|---|
| Control a TRV | permanently |
| Change device settings from Home Assistant | whenever you change something |
| Only receive buttons and sensors | for pairing only, if you have a Bluetooth proxy |

To use the ESP32 only for pairing and make it a proxy again:

1. Pair the device and press **Bindkey to log** (`bindkey_log_button`).
2. Save the bindkey, the passkey and the MAC address.
3. Flash the ESP32 with your `bluetooth_proxy` configuration again.
4. Home Assistant finds the device through the proxy and asks for the bindkey.
