# Testing

There are three layers, from fastest to most realistic.

| Layer | Command | Time | What it proves |
|---|---|---|---|
| Unit tests (79) | `ctest --test-dir build --output-on-failure` | < 1 s | logic: parser, state machine, control, alarms, stats, profiles, roles, queue, storage |
| Acceptance (25 checks) | `scripts/acceptance_test.sh build` | ~1 min | the real binaries end-to-end: socat + chamber-sim + PLC + chamberctl |
| Soak + sanitizers | `scripts/acceptance_test.sh build-asan --soak 60` | 60 min | no leaks or memory errors over time |

## Unit tests (`tests/`)

| File | Covers |
|---|---|
| `protocol_test.cpp` | checksum, split frames, garbage, resync, bad checksum, overlong frames, board reply parsing |
| `protocol_doc_test.cpp` | the example frames in the docs are correct |
| `sensor_codec_test.cpp` | °C / %RH register encoding, negative values, failure codes |
| `state_machine_test.cpp` | every transition, ramp interpolation, pause freezes the clock, large time steps |
| `control_loop_test.cpp` | PI clamp and anti-windup, hysteresis, compressor guard, feed-forward; **closed loop against the thermal model** |
| `alarms_test.cpp` | raise once, ack × clear × reset, severities |
| `statistics_test.cpp` | min/max/avg, out-of-tolerance periods, paused/ramp samples excluded |
| `profile_test.cpp` | valid profile, 10 kinds of invalid profile, path tricks, all shipped profiles load |
| `permissions_test.cpp` | operator / engineer / not logged in |
| `event_queue_test.cpp` | FIFO, urgent first, timeout, cross-thread wake-up, 4 producers, close |
| `storage_test.cpp` | SQLite round trip (in-memory DB), CSV header and columns |

The **closed-loop tests** run the real `ControlLoop` against the simulator's
`ThermalModel`, with 1 s ticks and sensor noise, exactly like the app. That's how
"±1 °C" is checked in milliseconds instead of hours.

## Acceptance script

`scripts/acceptance_test.sh` starts everything in a temp folder. It then sends
commands to both the simulator and the app, waits for the expected output and
prints PASS/FAIL per item. At the end it quits cleanly and checks the sanitizer
output. CI (`.github/workflows/ci.yml`) runs it on every push.

## Results measured while building this project

Environment: Ubuntu 24.04 container, GCC 13.3, libgpiod 1.6.3, libmodbus 3.1.10,
pymodbus 3.16.2.

| Check | Result |
|---|---|
| Build | clean, **0 warnings** with `-Wall -Wextra` |
| Unit tests | **79/79** (Debug and ASan builds) |
| valgrind on unit tests | 0 errors, "all heap blocks were freed". The 4 slow closed-loop tests were skipped under valgrind |
| Acceptance script, ASan build | **25/25**, including a 2-minute soak (3 cycles) and a clean exit with no ASan/LSan reports |
| E-stop, press → outputs off | **5–9 ms** over several runs (normal build), 8–9 ms (ASan build); limit 100 ms |
| Live 10-min `quick-demo` hold step | max error **0.44 °C**, 0.08 %RH (180 samples) |
| Closed loop: 2 h hold at 60 °C / 20 min at 10 °C / after a 7.7 °C/min ramp | 0.07 / 0.16 / 0.41 °C |

### Bugs found by the live tests (and fixed)

Kept here because they show why end-to-end tests matter. All five passed the unit tests.

1. **Manual heating allowed during an active over-temperature fault.**
   Now only `off` is accepted while a fault is active.
2. **The board kept heating after a lost link came back.** The "off" command
   couldn't reach it while the link was down. Now `ALL OFF` is sent on every reconnect.
3. **1.19 °C overshoot after a fast ramp**, so the ±1 °C acceptance failed. Fixed
   with set point feed-forward. The new closed-loop test reproduces 1.18 °C when
   feed-forward is switched off.
4. **The demo profile jumped the humidity target 50 → 70 %RH at the start of the
   hold**, giving a 20 %RH "out of tolerance" period. This was a profile design
   error; ramps now go to the hold's humidity.
5. An unacknowledged *warning* (Modbus down) blocked `start`. Warnings no longer block.

## What has NOT been verified (do this yourself)

- **The 1-hour ASan soak.** Run `scripts/acceptance_test.sh build-asan --soak 60`.
  Only the 2-minute version ran here (the sandbox stops processes between sessions).
- **macOS.** The code avoids Linux-only APIs outside `#ifdef __linux__`, and CI
  includes a macOS job. But it has not actually been compiled or run on a Mac yet.
- **Kernel simulators** (i2c-stub, gpio-sim) and the **libgpiod v2** code path.
  See the note at the end of [SIMULATORS.md](SIMULATORS.md).
- **Real hardware.** All numbers above are against simulators. Real chambers are
  slower and noisier, so the PI gains in `ControlLoop::Config` would need re-tuning.
