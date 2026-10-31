Changelog
=========

All notable changes to this project. Format follows [Keep a Changelog](https://keepachangelog.com/);
versions follow [semantic versioning](https://semver.org/).

Unreleased
----------

### Added

- `docker/check.sh` / `docker/check.ps1`: host test, `esphome config` and `esphome compile` in the
  pinned ESPHome image, with the toolchains and build output cached in Docker volumes.
- `tests/bthome/run_tests.sh`, the Linux counterpart of `run_tests.ps1`.

### Fixed

- Host test: the MAC is read from the private capture header instead of a placeholder. The MAC is part
  of the AES-CCM nonce, so the placeholder made every encrypted vector fail.
- Bridge: the queues that hand BTHome advertisements and GATT notifications from the NimBLE task
  to `loop()` are now guarded by a mutex and capped (64 and 16 entries). Before, they were
  unguarded `std::deque`s accessed from two tasks.
- Bridge: the RPC read buffer is emptied before the in-flight flag is cleared.
- `base.yaml`: `CONFIG_MBEDTLS_CCM_C` is enabled, otherwise encrypted BTHome decoding fails to link
  on current ESPHome/ESP-IDF.
