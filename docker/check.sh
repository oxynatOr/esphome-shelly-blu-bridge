#!/bin/sh
# Run the checks in Docker.
#
#   docker/check.sh [test|config|compile|all] [--all-examples] [--pull] [--clean-cache]
#
# test      host test of the BTHome parser (no ESPHome needed)
# config    esphome config for every example
# compile   esphome compile for door_window (ESP32) and c5_case (RISC-V); --all-examples builds all
# all       the three above (default)
set -eu
cd "$(dirname "$0")/.."

args=""
for a in "$@"; do
  case "$a" in
    --pull)
      docker compose -f docker/compose.yml pull
      ;;
    --clean-cache)
      docker volume rm esphome-cache shelly-blu-bridge-checks_esphome-build 2>/dev/null || true
      echo "cache volumes removed; the next compile downloads the toolchains again"
      ;;
    *)
      args="$args $a"
      ;;
  esac
done

# shellcheck disable=SC2086
exec docker compose -f docker/compose.yml run --rm esphome ${args:-all}
