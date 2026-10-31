Changelog
=========

All notable changes to this project. Format follows [Keep a Changelog](https://keepachangelog.com/);
versions follow [semantic versioning](https://semver.org/).

Unreleased
----------

### Fixed

- Bridge: the queues that hand BTHome advertisements and GATT notifications from the NimBLE task
  to `loop()` are now guarded by a mutex and capped (64 and 16 entries). Before, they were
  unguarded `std::deque`s accessed from two tasks.
- Bridge: the RPC read buffer is emptied before the in-flight flag is cleared.
- `base.yaml`: `CONFIG_MBEDTLS_CCM_C` is enabled, otherwise encrypted BTHome decoding fails to link
  on current ESPHome/ESP-IDF.
