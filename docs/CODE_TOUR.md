# Code tour: reading order

About 5,500 lines of C++. Read them in this order: each stop builds only on what
came before. Every file starts with a comment block. **Read that block first.**
It tells you what the file is for, before you look at how it works.

Times are rough estimates for someone at the "must know before day 1" level.

---

### Stop 1: Pure building blocks (1–2 h)
No threads, no hardware. Each of these has a matching test file in `tests/`.
Read them side by side.

| File | Concept you learn | Test |
|---|---|---|
| `common/TimeUtil.h` | `std::chrono`; steady vs system clock | `profile_test.cpp` (Duration) |
| `common/Protocol.h/.cpp` | byte-stream framing, checksums, an incremental parser | `protocol_test.cpp` |
| `common/SensorCodec.h` | bit operations, two's complement, `<cstdint>` | `sensor_codec_test.cpp` |
| `app/core/Types.h` | `enum class`, plain data structs | — |

**Try it:** in `protocol_test.cpp`, add a test that feeds a frame one byte at a time.

### Stop 2: The logic core (2–3 h)
All of it is hardware-free, so all of it is unit-tested.

| File | Concept | Test |
|---|---|---|
| `app/core/Profile.h/.cpp` | parsing JSON (nlohmann), validation with clear errors | `profile_test.cpp` |
| `app/core/StateMachine.h/.cpp` | an explicit state machine; "refuse illegal transitions" | `state_machine_test.cpp` |
| `app/core/ControlLoop.h/.cpp` | PI control, anti-windup, feed-forward, hysteresis | `control_loop_test.cpp` |
| `simulator/thermal_model.h/.cpp` | a tiny physics model (used by the closed-loop tests too) | `control_loop_test.cpp` |
| `app/core/Alarms.h/.cpp` | an alarm life cycle (active × acknowledged) | `alarms_test.cpp` |
| `app/core/Statistics.h/.cpp` | min/max/avg, finding out-of-tolerance periods | `statistics_test.cpp` |

**Try it:** in `control_loop_test.cpp`, set `heaterKff = 0` and watch
`FastRampDoesNotOvershootIntoHold` fail. That is the real bug the feed-forward fixed.

### Stop 3: Talking to hardware (2 h)
Look for **RAII** here: every file descriptor or handle is closed in a destructor.

| File | Concept |
|---|---|
| `common/SerialPort.h/.cpp` | POSIX `open`/`read`/`write`, `termios` raw mode, `poll()` timeouts, `errno` |
| `app/devices/IDevice.h` | an interface (pure virtual), so the same code drives every link |
| `app/devices/SerialDevice.h/.cpp` | request/reply with timeout, retry, and stale-reply handling |
| `common/I2cBus.h/.cpp` | `ioctl(I2C_SLAVE)` and `I2C_SMBUS`; a file-backed fake behind the same interface |
| `app/devices/I2cDevice.*` | raw register → °C / %RH |
| `common/FakeGpio.*`, `app/devices/GpioDevice.*` | libgpiod v1/v2 behind `#if`; a mutex-protected device |
| `app/devices/ModbusLink.*` | libmodbus client: write holding registers |

### Stop 4: Threads (2 h) — the heart
| File | Concept |
|---|---|
| `app/core/EventQueue.h` | `mutex` + `condition_variable` + `deque`; `wait_until` with a deadline |
| `app/core/ChamberController.h` | **read the header comment twice.** It explains the whole thread design |
| `app/core/ChamberController.cpp` | read in this order: `call()` → `controllerLoop()` → `tick()` → `safetyLoop()` → `onEstopPressed()` → `reactTo()` |

Questions to answer while reading:
1. Why can `StateMachine` and `AlarmManager` get away with having no mutex?
2. What does `status` read, and why does it never wait for the serial port?
3. Follow an E-stop from `safetyLoop()` to the `ALL OFF` frame. Which thread does what?
4. Why does `maintainLinks()` call `allOutputsOff()` after a reconnect?

(Answers: [ARCHITECTURE.md](ARCHITECTURE.md) §2 and §5.)

### Stop 5: User interface and storage (1 h)
| File | Concept |
|---|---|
| `app/cli/Permissions.*` | role table in one place |
| `app/cli/Console.*` | thread-safe printing; RAII terminal mode for `watch` |
| `app/cli/CommandLoop.*` | dispatch table of member-function pointers |
| `app/cli/Reports.*` | CSV export, summary text |
| `app/storage/Database.*` | SQLite with an RAII `Statement` wrapper |
| `app/storage/Config.*` | command-line parsing |
| `app/main.cpp` | wiring; why Ctrl-C still switches everything off |

### Stop 6: The simulators (30 min)
- `simulator/main.cpp` (`chamber-sim`): three threads (console, serial, physics) and one mutex. It's
  a good contrast to the app. Here a single lock is fine, because nothing is
  time-critical.
- `simulator/plc_sim.cpp` (`plc-sim`): standalone Modbus/TCP server built with `libmodbus`
  that prints decoded holding registers `0..9`.

---

## How to add things (common tasks)

**A new console command**
1. Write `std::string CommandLoop::cmdFoo(const Args&)` (declare it in the header).
2. Add `{"foo", &CommandLoop::cmdFoo}` to the table in the `CommandLoop` constructor.
3. Give it a role in `Permissions.cpp`, and add a case to `permissions_test.cpp`.
4. If it changes hardware or state, add a `ChamberController` method that uses `call()`.

**A new alarm**
1. Add an `AlarmCode`, plus its text and severity in `Alarms.cpp`.
2. Raise and clear it in `ChamberController::checkConditions()`.
   `reactTo()` already handles the severity.

**A new serial device / command**
1. Simulator: answer it in `handleRequest()` (`simulator/main.cpp`).
2. App: add a typed method in `SerialDevice`, and a reply parser in the `board::`
   namespace with a test.
3. Document it in [PROTOCOL.md](PROTOCOL.md).

## Debugging tips
- `--verbose` prints every serial frame and debug line. `chamber-sim --verbose`
  shows the other side.
- `log --tail 50` inside the app, or `tail -f chamberctl.log` in another terminal.
- `sqlite3 chamber.db "select * from samples order by t_ms desc limit 5"`
- Memory errors: build with `-DENABLE_ASAN=ON`, or run `valgrind ./build/unit_tests`.
- In VS Code: F5 with a breakpoint in `ChamberController::tick()`.
  (A paused debugger stops the 1 s tick, so expect "link lost" alarms when you resume.)
