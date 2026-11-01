#!/bin/sh
# Builds the firmware of ONE node in the ESPHome image. Started by docker/build.sh or build.ps1.
#
#   build-node.sh <node.yaml, relative to the repository> [--config-only] [--upload <ip>]
#
# The repository is mounted read-only at /work. The node's folder (YAML, secrets.yaml, usr/, ...)
# is copied to /tmp/node, and the checkout's components/ appear there as custom_components/, which is
# the layout of the Home Assistant ESPHome add-on. A node that says `source: custom_components`
# therefore builds against exactly the code in this checkout. Results go to /out.
set -eu

[ $# -ge 1 ] || { echo "usage: build-node.sh <node.yaml> [--config-only] [--upload <ip>]"; exit 2; }
NODE=$1
shift
CONFIG_ONLY=0
DUMMY=0
NO_RELATION=0
UPLOAD=""
while [ $# -gt 0 ]; do
  case "$1" in
    --config-only) CONFIG_ONLY=1; shift ;;
    # Lists what else is missing: secrets the YAML uses but secrets.yaml lacks get a dummy value
    # in the scratch copy. Only allowed together with --config-only, so no firmware ever carries one.
    --dummy-secrets) DUMMY=1; shift ;;
    # For a config written for a newer ESPHome than the pinned image: drop `relation: child` lines
    # (device sub-device option) from the scratch copy only. The YAML in your folder is not touched,
    # but Home Assistant will not see the sub-devices as children of this node for such a build.
    --without-relation) NO_RELATION=1; shift ;;
    --upload) UPLOAD=${2:?--upload needs an IP address}; shift 2 ;;
    *) echo "unknown option: $1"; exit 2 ;;
  esac
done

SRC=/work
WORK=/tmp/node
[ -f "$SRC/$NODE" ] || { echo "not found in the repository: $NODE"; exit 2; }
NODE_DIR=$(dirname "$NODE")
NAME=$(basename "$NODE" .yaml)

rm -rf "$WORK"
mkdir -p "$WORK"
(cd "$SRC/$NODE_DIR" && tar --exclude=./firmware -cf - .) | (cd "$WORK" && tar -xf -)
rm -rf "$WORK/custom_components"
cp -r "$SRC/components" "$WORK/custom_components"
cd "$WORK"

if [ "$NO_RELATION" = 1 ]; then
  n=$(grep -cE '^[[:space:]]*relation:[[:space:]]*child[[:space:]]*$' "$NAME.yaml" || true)
  sed -i -E '/^[[:space:]]*relation:[[:space:]]*child[[:space:]]*$/d' "$NAME.yaml"
  echo "Dropped $n 'relation: child' line(s) from the build copy (your YAML is unchanged)."
fi

if [ "$DUMMY" = 1 ]; then
  [ "$CONFIG_ONLY" = 1 ] || { echo "--dummy-secrets only works together with --config-only"; exit 2; }
  touch secrets.yaml
  # The file may end without a newline; do not glue the first dummy onto its last line.
  [ -z "$(tail -c 1 secrets.yaml)" ] || echo >> secrets.yaml
  for s in $(grep -rhoE '!secret +[A-Za-z0-9_]+' . --include='*.yaml' | awk '{print $2}' | sort -u); do
    if ! grep -qE "^${s}:" secrets.yaml; then
      echo "secret missing in secrets.yaml (dummy used for this check): $s"
      echo "${s}: dummy" >> secrets.yaml
    fi
  done
fi

# `esphome config` prints the resolved configuration, keys included. On failure only the first lines
# (the error and its location) and lines with error words are shown, with secret-looking values hidden.
if ! esphome config "$NAME.yaml" > /tmp/config.log 2>&1; then
  echo "Configuration check failed:"
  # ESPHome marks the failing spot with "[source file:line]" and writes the message right below it.
  { grep -E '^(ERROR|INFO)' /tmp/config.log | head -n 5
    grep -nE -A4 '\[source ' /tmp/config.log | head -n 60
    grep -inE 'invalid|not found|no such|cannot|unable|required|unknown|expected|not a valid|must be|already|please check' /tmp/config.log | head -n 30
  } | sed -E 's/((key|password|pw|pass|psk|token|secret)[A-Za-z_]*:[[:space:]]*).*/\1<hidden>/I' | awk '!seen[$0]++'
  exit 1
fi
echo "Configuration is valid."
[ "$CONFIG_ONLY" = 1 ] && exit 0

touch /tmp/marker
esphome compile "$NAME.yaml"

FACTORY=$(find /build/build -maxdepth 3 -name firmware.factory.bin -newer /tmp/marker | head -n 1)
[ -n "$FACTORY" ] || { echo "no firmware.factory.bin found after the build"; exit 1; }
OTA=$(dirname "$FACTORY")/firmware.ota.bin
cp "$FACTORY" "/out/$NAME.factory.bin"
cp "$OTA" "/out/$NAME.ota.bin"
echo
echo "Firmware written to local/_esphome/firmware/:"
for f in "$NAME.factory.bin" "$NAME.ota.bin"; do
  printf '  %-34s %8s bytes  sha256 %s\n' "$f" "$(wc -c < "/out/$f")" "$(sha256sum "/out/$f" | cut -c1-16)"
done

if [ -n "$UPLOAD" ]; then
  echo
  echo "Uploading over the air to $UPLOAD ..."
  esphome upload "$NAME.yaml" --device "$UPLOAD"
fi
