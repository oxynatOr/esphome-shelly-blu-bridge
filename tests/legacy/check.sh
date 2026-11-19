#!/bin/sh
# Runs inside the ESPHome image, from the repository copy docker/run-checks.sh makes. The YAML with the
# option names of earlier versions must validate, and every old name must be reported with a warning.
set -u

cd "$(dirname "$0")"
sed -i 's#source: github://oxynatOr/esphome-shelly-blu-bridge@main#source: { type: local, path: ../../components }#' legacy_keys.yaml
cp ../../examples/secrets.yaml secrets.yaml

esphome config legacy_keys.yaml > out.txt 2>&1
rc=$?
cat out.txt
[ "$rc" = 0 ] || { echo "esphome config failed ($rc)"; exit 1; }

missing=0
while IFS= read -r want; do
  if ! grep -q -F "$want" out.txt; then
    echo "missing warning: $want"
    missing=1
  fi
done <<'EOF'
'read_button' is deprecated
'on_button_press' is deprecated
'on_button_hold' is deprecated
'multiclick_speed_sensor' is deprecated
'name' has no effect
'multiclick_button' (cycles the speed) is deprecated
EOF
exit $missing
