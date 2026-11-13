#!/bin/sh
# Runs inside the ESPHome image. Started by docker/check.sh or docker/check.ps1.
#
#   run-checks.sh [test|config|compile|all] [--all-examples]
#
# The repository is mounted read-only at /work. Everything happens in a copy under /tmp/repo, so
# the examples can point at the local components and get placeholder secrets without touching
# the checkout. Build output and toolchains live in the volumes behind /build and /cache.
set -eu

STAGE=${1:-all}
[ $# -gt 0 ] && shift
ALL_EXAMPLES=0
for arg in "$@"; do
  [ "$arg" = "--all-examples" ] && ALL_EXAMPLES=1
done

# Compiled by default: one classic ESP32 and one RISC-V target.
DEFAULT_COMPILE="door_window c5_case"
# Known not to build on the pinned ESPHome (see ROADMAP.md): validated, never compiled.
CONFIG_ONLY="trv"

SRC=/work
REPO=/tmp/repo
LOGS=/tmp/logs

rm -rf "$REPO" "$LOGS"
mkdir -p "$REPO" "$LOGS"
(cd "$SRC" && tar --exclude=./.git --exclude=./local --exclude=./.claude --exclude=./secrets.yaml -cf - .) |
  (cd "$REPO" && tar -xf -)

# The host test decodes captured advertisements, and that capture is private (it carries a real
# bindkey, so it is not in the repository). Take just that one file, only when it exists.
VECTORS_REL="local/_logs/Shelly BLU Door Window/sbdw-002c_vectors.txt"
HAVE_VECTORS=0
if [ -f "$SRC/$VECTORS_REL" ]; then
  mkdir -p "$REPO/$(dirname "$VECTORS_REL")"
  cp "$SRC/$VECTORS_REL" "$REPO/$VECTORS_REL"
  HAVE_VECTORS=1
fi

cd "$REPO"
sed -i 's#source: github://oxynatOr/esphome-shelly-blu-bridge@main#source: { type: local, path: ../components }#' examples/*.yaml
KEY=$(python3 -c 'import base64,os;print(base64.b64encode(os.urandom(32)).decode())')
cat > examples/secrets.yaml <<EOF
wifi_ssid: "test"
wifi_password: "testtest123"
ap_password: "testtest123"
api_encryption_key: "$KEY"
ota_password: "test"
EOF

failed=0
summary=""

record() {  # name status seconds
  summary="$summary$(printf '  %-10s %-24s %4ss' "$2" "$1" "$3")
"
  [ "$2" = "OK" ] || [ "$2" = "SKIPPED" ] || failed=1
}

run_step() {  # label, command...
  label=$1
  shift
  start=$(date +%s)
  if "$@" > "$LOGS/$label.log" 2>&1; then
    record "$label" OK $(( $(date +%s) - start ))
  else
    record "$label" FAILED $(( $(date +%s) - start ))
    echo "---- $label failed, last lines of the log:"
    tail -n 25 "$LOGS/$label.log"
  fi
}

example_list() {
  for f in examples/*.yaml; do
    n=$(basename "$f" .yaml)
    [ "$n" = secrets ] && continue
    echo "$n"
  done
}

if [ "$STAGE" = test ] || [ "$STAGE" = all ]; then
  if [ "$HAVE_VECTORS" = 1 ]; then
    run_step "host-test" sh tests/bthome/run_tests.sh
  else
    echo "host test skipped: '$VECTORS_REL' is not in this checkout (private capture)"
    record "host-test" SKIPPED 0
  fi
fi

# H&T parser test: only public vectors, so it runs in every checkout.
if [ "$STAGE" = test ] || [ "$STAGE" = all ]; then
  run_step "host-test-ht" sh tests/bthome/run_tests_ht.sh
fi

if [ "$STAGE" = config ] || [ "$STAGE" = all ]; then
  for n in $(example_list); do
    run_step "config:$n" sh -c "cd examples && esphome config $n.yaml"
  done
fi

if [ "$STAGE" = compile ] || [ "$STAGE" = all ]; then
  if [ "$ALL_EXAMPLES" = 1 ]; then
    targets=$(example_list)
  else
    targets=$DEFAULT_COMPILE
  fi
  for n in $targets; do
    case " $CONFIG_ONLY " in
      *" $n "*)
        echo "skipping compile of '$n' (known not to build, config only)"
        continue
        ;;
    esac
    run_step "compile:$n" sh -c "cd examples && esphome compile $n.yaml"
  done
fi

echo
echo "Result:"
printf '%s' "$summary"
if [ "$failed" = 0 ]; then
  echo "All checks passed."
else
  echo "Some checks FAILED. Full logs are in $LOGS inside the container."
fi
exit "$failed"
