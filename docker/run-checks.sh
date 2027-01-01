#!/bin/sh
# Runs inside the ESPHome image. Started by docker/check.sh or docker/check.ps1.
#
#   run-checks.sh [test|config|compile|all] [--all-examples] [label]
#   run-checks.sh gen [label]          generated main.cpp of every example -> /build/gen/<label>/
#   run-checks.sh compare <a> <b>      diff of two labels: main.cpp and the RAM/Flash lines
#
# The repository is mounted read-only at /work. Everything happens in a copy under /tmp/repo, so
# the examples can point at the local components and get placeholder secrets without touching
# the checkout. Build output and toolchains live in the volumes behind /build and /cache.
#
# `label` (default "current") names a snapshot kept in the build volume, so a refactor can be
# compared with its baseline: run `gen before` and `compile --all-examples before` on the old
# tree, the same with `after` on the new one, then `compare before after`.
set -eu

STAGE=${1:-all}
[ $# -gt 0 ] && shift
ALL_EXAMPLES=0
LABEL=current
LABEL_B=
for arg in "$@"; do
  case "$arg" in
    --all-examples) ALL_EXAMPLES=1 ;;
    --*) ;;
    *) if [ "$LABEL" = current ]; then LABEL=$arg; else LABEL_B=$arg; fi ;;
  esac
done

# Compiled by default: one classic ESP32 and one RISC-V target.
DEFAULT_COMPILE="door_window c5_case trv"
# Examples that are only validated, never compiled (none at the moment; the TRV builds again).
CONFIG_ONLY=${CONFIG_ONLY-}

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

# quick_start.yaml loads a release from GitHub. Serve this checkout under that version instead: the tag of the next
# release does not exist yet while it is being checked, and this way the check covers what is about to be released.
REPO_URL=https://github.com/oxynatOr/esphome-shelly-blu-bridge
QS_TAG=$(sed -n 's/^ *ref: *\([^ ]*\).*/\1/p' examples/quick_start.yaml | head -n 1)
rm -rf /tmp/release
cp -r "$REPO" /tmp/release
rm -rf /tmp/release/local
(
  cd /tmp/release
  git init -q
  git add -A
  git -c user.name=check -c user.email=check@localhost commit -qm "checkout"
  git tag "$QS_TAG"
)
git config --global --add safe.directory '*'
git config --global "url.file:///tmp/release/.git.insteadOf" "$REPO_URL.git"
git config --global --add "url.file:///tmp/release/.git.insteadOf" "$REPO_URL"
# ESPHome keeps its clones in the build volume for a day: drop the ones of this repository from the last run.
for d in /build/packages/* /build/external_components/*; do
  if [ -d "$d/.git" ] && git config -f "$d/.git/config" remote.origin.url | grep -q "^$REPO_URL"; then
    rm -rf "$d"
  fi
done

if [ "$STAGE" = gen ]; then
  # A fixed key keeps the generated code reproducible, so two runs can be compared byte for byte.
  KEY="MDEyMzQ1Njc4OWFiY2RlZjAxMjM0NTY3ODlhYmNkZWY="
else
  KEY=$(python3 -c 'import base64,os;print(base64.b64encode(os.urandom(32)).decode())')
fi
cat > examples/secrets.yaml <<EOF
wifi_ssid: "test"
wifi_password: "testtest123"
ap_password: "testtest123"
api_encryption_key: "$KEY"
ota_encryption_key: "$KEY"
eth_gateway: "10.0.0.1"
eth_subnet: "255.255.255.0"
eth_dns_local: "10.0.0.1"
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
    run_step "host-test" sh tests/host/bthome/run_tests.sh
  else
    echo "host test skipped: '$VECTORS_REL' is not in this checkout (private capture)"
    record "host-test" SKIPPED 0
  fi
fi

# H&T, Motion and Door/Window ZB tests: only public vectors, so they run in every checkout.
if [ "$STAGE" = test ] || [ "$STAGE" = all ]; then
  run_step "host-test-ht" sh tests/host/bthome/run_tests_ht.sh
  run_step "host-test-motion" sh tests/host/bthome/run_tests_motion.sh
  run_step "host-test-dw-zb" sh tests/host/bthome/run_tests_dw_zb.sh
fi

# The pure parts of the bridge and the tasks against fakes: UUID tables, base64url, RPC frame, NVS record, text
# helpers, ProvisioningTask (fake link, fake timers), PairingCoordinator.
if [ "$STAGE" = test ] || [ "$STAGE" = all ]; then
  run_step "host-test-pure" sh tests/host/run_tests.sh
fi

if [ "$STAGE" = config ] || [ "$STAGE" = all ]; then
  for n in $(example_list); do
    run_step "config:$n" sh -c "cd examples && esphome config $n.yaml"
  done
fi

# Options of earlier versions still validate, and each one says what replaced it.
if [ "$STAGE" = config ] || [ "$STAGE" = all ]; then
  run_step "config:legacy_keys" sh tests/legacy/check.sh
fi

# Which passkey a device ends up with: rejected when it equals the PIN the device uses, inherited from the bridge.
if [ "$STAGE" = config ] || [ "$STAGE" = all ]; then
  run_step "config:passkeys" sh tests/passkeys/check.sh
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
    # Keep the size lines of the build, so a later run can be compared against them.
    mkdir -p "/build/sizes/$LABEL"
    grep -hE '^(RAM|Flash):' "$LOGS/compile:$n.log" > "/build/sizes/$LABEL/$n.txt" 2>/dev/null || true
  done
fi

# The C++ ESPHome generates for each example, without compiling it. Shows whether a change on
# the Python side altered what ends up in the firmware.
if [ "$STAGE" = gen ]; then
  mkdir -p "/build/gen/$LABEL"
  for n in $(example_list); do
    # A fresh data dir per example: ESPHome leaves main.cpp alone when nothing changed, so a
    # shared one would hide it from the lookup below.
    work="/build/gen-work/$LABEL/$n"
    rm -rf "$work"
    run_step "gen:$n" sh -c "cd examples && ESPHOME_DATA_DIR=$work esphome compile --only-generate $n.yaml"
    main=$(find "$work" -name main.cpp 2>/dev/null | head -n 1)
    if [ -n "$main" ]; then
      cp "$main" "/build/gen/$LABEL/$n.cpp"
    else
      echo "no main.cpp found for $n"
      failed=1
    fi
  done
fi

if [ "$STAGE" = compare ]; then
  if [ -z "$LABEL_B" ]; then
    echo "usage: run-checks.sh compare <label-a> <label-b>"
    exit 2
  fi
  differ=0
  for kind in gen sizes; do
    for a in /build/$kind/$LABEL/*; do
      [ -e "$a" ] || continue
      f=$(basename "$a")
      b=/build/$kind/$LABEL_B/$f
      if [ ! -e "$b" ]; then
        echo "only in $LABEL: $kind/$f"
      elif cmp -s "$a" "$b"; then
        echo "same:    $kind/$f"
      else
        echo "DIFFERS: $kind/$f"
        differ=1
        diff "$a" "$b" | head -n 40
      fi
    done
  done
  [ "$differ" = 0 ] && echo "No differences between $LABEL and $LABEL_B."
  exit "$differ"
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
