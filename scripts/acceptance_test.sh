#!/usr/bin/env bash
# =============================================================================
# acceptance_test.sh — runs the whole system and checks the acceptance list.
#
#   scripts/acceptance_test.sh [BUILD_DIR] [--soak MINUTES]
#
# It starts everything itself (socat pty pair, chamber-sim, the Modbus PLC
# simulator if pymodbus is installed, chamberctl), feeds commands to the
# simulator and to chamberctl, and checks their output:
#
#   1. connect + self-test 10/10
#   2. operator cannot run set / profile / reset
#   3. door open pauses; resume needs door closed + ack
#   4. E-stop aborts and unlocks the door (reports the reaction time)
#   5. over-temperature (I2C sensor) raises a fault; manual heat refused
#   6. lost serial link aborts the test; reconnect works; outputs forced off
#   7. Modbus PLC sees the state (if pymodbus is available)
#   8. history + export produce a CSV
#   9. --soak N: repeats start/door/stop cycles for N minutes, then quits.
#      With an AddressSanitizer build any leak or memory error fails the run.
#
# Works on Linux and macOS. All files go to a temp folder printed at start.
# =============================================================================
set -u

BUILD="${1:-build}"
SOAK_MIN=0
if [[ "${2:-}" == "--soak" ]]; then SOAK_MIN="${3:-60}"; fi
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
[[ "$BUILD" = /* ]] || BUILD="$ROOT/$BUILD"
for bin in chamberctl chamber-sim; do
  [[ -x "$BUILD/$bin" ]] || { echo "missing $BUILD/$bin — build first"; exit 2; }
done

WORK="$(mktemp -d "${TMPDIR:-/tmp}/chamber-accept.XXXXXX")"
I2C="$WORK/i2c.txt"; GPIO="$WORK/gpio"; PORT=$((5100 + RANDOM % 800))
echo "work dir: $WORK"
cd "$WORK" || exit 2
touch sim.in app.in
PIDS=()
cleanup() { for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done; }
trap cleanup EXIT

PASS=0; FAIL=0
ok()   { echo "  PASS  $1"; PASS=$((PASS + 1)); }
bad()  { echo "  FAIL  $1"; FAIL=$((FAIL + 1)); }
app()  { printf '%s\n' "$@" >> app.in; }
sim()  { printf '%s\n' "$@" >> sim.in; }

# expect PATTERN TIMEOUT_S DESCRIPTION  — waits until app.out (after the
# current mark) contains PATTERN.
MARK=0
mark() { MARK=$(wc -c < app.out); }
expect() {
  local pat="$1" t="$2" what="$3" i
  for ((i = 0; i < t * 10; i++)); do
    if tail -c +$((MARK + 1)) app.out | grep -aqE -- "$pat"; then ok "$what"; return 0; fi
    sleep 0.1
  done
  bad "$what   (no '$pat' within ${t}s)"; return 1
}

# --- start everything ------------------------------------------------------------
socat pty,raw,echo=0,link="$WORK/ttyA" pty,raw,echo=0,link="$WORK/ttyB" >socat.log 2>&1 &
PIDS+=($!); sleep 1
MODBUS_ARGS=()
if python3 -c "import pymodbus" 2>/dev/null; then
  python3 "$ROOT/scripts/plc_sim.py" --port "$PORT" --every 1 >plc.log 2>&1 &
  PIDS+=($!); MODBUS_ARGS=(--modbus "127.0.0.1:$PORT"); sleep 1.5
else
  echo "  (pymodbus not installed: Modbus checks skipped)"
fi
tail -f sim.in | "$BUILD/chamber-sim" --port "$WORK/ttyA" --i2c "file:$I2C" --gpio "file:$GPIO" >sim.out 2>&1 &
PIDS+=($!); sleep 0.8
tail -f app.in | "$BUILD/chamberctl" --serial "$WORK/ttyB" ${MODBUS_ARGS[@]+"${MODBUS_ARGS[@]}"} --i2c "file:$I2C" \
    --gpio "file:$GPIO" --profiles "$ROOT/profiles" --db "$WORK/chamber.db" --log "$WORK/chamberctl.log" \
    --compressor-min-off 20 >app.out 2>app.err &
APP_PID=$!; PIDS+=($APP_PID); sleep 0.8

echo "== connect and roles"
mark; app "login operator" "connect"
expect "self-test: 10/10 devices responding" 10 "connect + self-test 10/10"
mark; app "set heater 40" "profile list" "reset"
expect "'set' needs the engineer role" 3 "operator refused: set"
expect "'profile' needs the engineer role" 3 "operator refused: profile"
expect "'reset' needs the engineer role" 3 "operator refused: reset"

echo "== door interlock"
mark; app "start quick-demo"
expect "RUN +step 1/3 RAMP" 10 "test starts (pre-check passed, door locked)"
sleep 2; mark; sim "door open"
expect "door opened -> PAUSED" 3 "door open pauses the test"
mark; app "resume"; expect "close the door first" 3 "resume refused while door open"
sim "door close"; sleep 0.5
mark; app "resume"; expect "acknowledge the alarms first" 3 "resume refused until acked"
mark; app "ack all" "resume"; expect "RUN +step 1/3" 3 "resume after close + ack"

echo "== E-stop"
sleep 1; mark; sim "estop press"
expect "E-stop pressed: outputs off [0-9.]+ ms" 3 "E-stop aborts the test"
LAT=$(tail -c +$((MARK + 1)) app.out | grep -aoE "outputs off [0-9.]+ ms" | grep -oE "[0-9.]+" | head -1)
if [[ -n "$LAT" ]] && awk "BEGIN{exit !($LAT < 100)}"; then ok "E-stop reaction ${LAT} ms < 100 ms"; else bad "E-stop reaction '${LAT}' ms"; fi
sim "status"; sleep 0.5
if grep -aq "lock unlocked" sim.out; then ok "door unlocked after E-stop"; else bad "door unlocked after E-stop"; fi
sim "estop release"; sleep 0.5
app "login engineer"; mark; app "ack all" "reset"; expect "state -> IDLE" 3 "ack + reset returns to IDLE"

echo "== over-temperature"
mark; sim "fault overtemp"
expect "over-temperature 95.0 C" 4 "over-temperature alarm from the I2C sensor"
mark; app "set heater 30"; expect "a fault alarm is active" 3 "manual heating refused during fault"
sim "fault overtemp off"; sleep 2.5; app "ack all" "reset"; sleep 0.5

echo "== serial link loss and reconnect"
mark; app "start quick-demo"; expect "RUN +step 1/3" 10 "test restarted"
sleep 2; mark; sim "mute on"
expect "no reply from chamber board .* -> ABORTED" 8 "lost serial link aborts the test"
mark; sim "mute off"
expect "serial link restored" 8 "serial reconnect"
sleep 1.5; sim "status"; sleep 0.5
if grep -a "air .* C .*heater" sim.out | tail -1 | grep -aq "heater 0%.*fan OFF"; then ok "outputs forced off after reconnect"; else bad "outputs forced off after reconnect"; fi
app "ack all" "reset"; sleep 0.5

if [[ ${#MODBUS_ARGS[@]} -gt 0 ]]; then
  echo "== Modbus"
  if grep -aq "heartbeat=.* alive" plc.log; then ok "PLC receives state, values and alarm flag"; else bad "PLC receives data"; fi
fi

echo "== data"
mark; app "history"; expect "quick-demo" 3 "history lists the tests"
mark; app "export 1 $WORK/report.csv"; expect "rows -> " 3 "export writes CSV + summary"
if head -1 report.csv 2>/dev/null | grep -q "^time,t_ms,step"; then ok "CSV has the header row"; else bad "CSV header"; fi

if (( SOAK_MIN > 0 )); then
  echo "== soak for $SOAK_MIN min (start / door / stop cycles)"
  END=$(( $(date +%s) + SOAK_MIN * 60 )); CYCLES=0
  while (( $(date +%s) < END )); do
    app "start quick-demo"; sleep 20
    sim "door open"; sleep 2; sim "door close"; sleep 1
    app "ack all" "resume" "status"; sleep 20
    app "stop" "history" "ack all" "reset"; sleep 3
    CYCLES=$((CYCLES + 1))
    kill -0 "$APP_PID" 2>/dev/null || { bad "chamberctl died during soak"; break; }
  done
  ok "soak finished: $CYCLES cycles"
fi

echo "== shutdown"
app "quit --force"
for ((i = 0; i < 100; i++)); do kill -0 "$APP_PID" 2>/dev/null || break; sleep 0.1; done
if kill -0 "$APP_PID" 2>/dev/null; then bad "chamberctl did not exit"; else ok "clean exit"; fi
if grep -aqE "AddressSanitizer|LeakSanitizer" app.err; then
  bad "sanitizer reported problems (see $WORK/app.err)"
else
  ok "no AddressSanitizer / LeakSanitizer reports"
fi

echo
echo "passed $PASS, failed $FAIL   (logs in $WORK)"
(( FAIL == 0 ))
