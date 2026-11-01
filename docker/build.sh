#!/bin/sh
# Build the firmware of one node in Docker, from your private config in local/_esphome.
#
#   docker/build.sh [node.yaml] [--config-only] [--upload <ip>]
#
# node.yaml   path inside the repository; defaults to the only YAML in local/_esphome
# --config-only   validate only, no compile
# --upload <ip>   after the build, flash over the air to that address
#
# Results: local/_esphome/firmware/<node>.factory.bin (first flash over USB) and
#          local/_esphome/firmware/<node>.ota.bin (update over Wi-Fi). Everything under local/ is git-ignored.
set -eu
cd "$(dirname "$0")/.."

if ! docker info > /dev/null 2>&1; then
  echo "Docker is not running. Please start Docker Desktop and run this again."
  exit 1
fi

node=""
rest=""
for a in "$@"; do
  case "$a" in
    --*) rest="$rest $a" ;;
    *) if [ -z "$node" ] && [ "${prev:-}" != "--upload" ]; then node=$a; else rest="$rest $a"; fi ;;
  esac
  prev=$a
done

if [ -z "$node" ]; then
  set -- $(ls local/_esphome/*.yaml 2> /dev/null | grep -v '/secrets\.yaml$' || true)
  [ $# -eq 1 ] || { echo "Put exactly one node YAML in local/_esphome, or pass its path."; exit 2; }
  node=$1
fi

mkdir -p local/_esphome/firmware
# shellcheck disable=SC2086
exec docker compose -f docker/compose.yml run --rm build "$node" $rest
