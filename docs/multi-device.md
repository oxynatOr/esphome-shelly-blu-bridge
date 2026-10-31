# Several devices on one bridge

[← Back to the README](../README.md)

One ESP32 serves any number of devices: include one package block per device, each with its
own `slug`, `name` and `mac`, as in [`examples/multi_device.yaml`](../examples/multi_device.yaml).

To show every Shelly device as its own device in Home Assistant, declare ESPHome
[sub-devices](https://esphome.io/components/esphome/#sub-devices) and put `device_id:` on the
entities of a device:

```yaml
esphome:
  devices:
    - id: office_window_device
      name: "Office Window"

shelly_blu_door_window:
  - id: office_window
    bridge_id: ble_bridge
    mac_address: "AA:BB:CC:00:00:02"
    window:
      name: "Window"
      device_id: office_window_device
    battery:
      name: "Battery"
      device_id: office_window_device
```
