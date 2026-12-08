#!/usr/bin/env bash
# =============================================================================
# run.sh — launch chamber-sim + chamberctl locally.
#
# Usage:
#   ./scripts/run.sh          All-in-one mode (1 terminal; simulator in background)
#   ./scripts/run.sh serial   Terminal 1: virtual serial cable (socat)
#   ./scripts/run.sh sim      Terminal 2: simulated chamber (interactive)
#   ./scripts/run.sh ctl      Terminal 3: chamber controller CLI
#   ./scripts/run.sh plc      Optional: Modbus/TCP facility PLC simulator
#
# Optional env:
#   BUILD=/path/to/build      Override build directory (default: <repo>/build)
# =============================================================================
set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD="${BUILD:-$ROOT/build}"
TTY_SIM="/tmp/ttyA"
TTY_CTL="/tmp/ttyB"
SIM_LOG="/tmp/chamber-sim.log"

usage() {
  sed -n '3,12p' "$0" | sed 's/^# \{0,1\}//'
}

require_bin() {
  local bin="$1"
  if [[ ! -x "$BUILD/$bin" ]]; then
    echo "error: missing $BUILD/$bin (build first with: cmake --build build)" >&2
    exit 2
  fi
}

run_serial() {
  rm -f "$TTY_SIM" "$TTY_CTL"
  trap 'rm -f "$TTY_SIM" "$TTY_CTL"' EXIT
  echo "Starting virtual serial cable: $TTY_SIM <-> $TTY_CTL"
  exec socat pty,raw,echo=0,link="$TTY_SIM" pty,raw,echo=0,link="$TTY_CTL"
}

run_sim() {
  require_bin chamber-sim
  if [[ ! -e "$TTY_SIM" ]]; then
    echo "error: $TTY_SIM not found (start './scripts/run.sh serial' first)" >&2
    exit 1
  fi
  cd "$ROOT" || exit 2
  exec "$BUILD/chamber-sim" --port "$TTY_SIM"
}

run_ctl() {
  require_bin chamberctl
  if [[ ! -e "$TTY_CTL" ]]; then
    echo "error: $TTY_CTL not found (start './scripts/run.sh serial' first)" >&2
    exit 1
  fi
  cd "$ROOT" || exit 2
  exec "$BUILD/chamberctl" --serial "$TTY_CTL"
}

run_plc() {
  require_bin plc-sim
  cd "$ROOT" || exit 2
  exec "$BUILD/plc-sim"
}

run_all() {
  require_bin chamber-sim
  require_bin chamberctl

  pkill -f "$BUILD/chamber-sim" 2>/dev/null || true
  pkill -f "socat.*$TTY_SIM" 2>/dev/null || true
  rm -f "$TTY_SIM" "$TTY_CTL"

  local pids=()
  cleanup() {
    for p in ${pids[@]+"${pids[@]}"}; do
      kill "$p" 2>/dev/null || true
    done
    rm -f "$TTY_SIM" "$TTY_CTL"
  }
  trap cleanup EXIT

  cd "$ROOT" || exit 2

  socat pty,raw,echo=0,link="$TTY_SIM" pty,raw,echo=0,link="$TTY_CTL" >/tmp/chamber-socat.log 2>&1 &
  pids+=($!)

  local i
  for ((i = 0; i < 30; i++)); do
    [[ -e "$TTY_SIM" && -e "$TTY_CTL" ]] && break
    sleep 0.1
  done
  if [[ ! -e "$TTY_SIM" || ! -e "$TTY_CTL" ]]; then
    echo "error: socat failed to create $TTY_SIM / $TTY_CTL (see /tmp/chamber-socat.log)" >&2
    exit 1
  fi

  # Keep stdin open with tail -f /dev/null so backgrounded chamber-sim does not
  # suspend on SIGTTIN or exit on EOF.
  tail -f /dev/null | "$BUILD/chamber-sim" --port "$TTY_SIM" >"$SIM_LOG" 2>&1 &
  pids+=($!)
  sleep 0.3

  echo "chamber-sim running in background (log: $SIM_LOG)"
  "$BUILD/chamberctl" --serial "$TTY_CTL"
}

case "${1:-all}" in
  all)       run_all ;;
  serial)    run_serial ;;
  sim)       run_sim ;;
  ctl)       run_ctl ;;
  plc)       run_plc ;;
  -h|--help) usage ;;
  *)
    echo "error: unknown mode '$1'" >&2
    usage >&2
    exit 2
    ;;
esac
