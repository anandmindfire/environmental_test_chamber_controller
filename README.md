# Environmental Test Chamber Controller (`chamberctl`)

A C++17 console application that runs temperature/humidity test profiles on a
**simulated** environmental test chamber. For example: ramp to 60 °C, hold for 2 h
at 85 %RH, then cool down. It drives 10 devices over four kinds of links
(serial, I2C, GPIO, Modbus/TCP). It also watches the safety inputs, raises
alarms, logs data to SQLite and exports reports.

Everything runs without real hardware. A companion program, `chamber-sim`,
pretends to be the chamber: the controller board, the air physics and the
sensors.

```
chamber> login engineer
OK  logged in as engineer
chamber> connect
OK  serial, i2c, gpio, modbus connected
OK  self-test: 10/10 devices responding
OK   facility PLC (Modbus 127.0.0.1:5020)
chamber> start quick-demo
test 1
RUN    step 1/3 RAMP   22.0 C (22.0 -> 45.0)   40.0 %RH (70)   3m00s left   heater 0%  cmp off  hum 0%  fan ON   door LOCKED
[ALARM 0002] door opened -> PAUSED
chamber> resume
ERR close the door first
chamber> ack 2
OK  alarm 2 acknowledged
chamber> resume
RUN    step 1/3 RAMP   26.9 C (28.7 -> 45.0)   47.5 %RH (70)   2m07s left   heater 0%  cmp off  hum 0%  fan ON   door LOCKED
[ALARM 0003] E-stop pressed: outputs off 5 ms after the press -> ABORTED, door unlocked
```
*(This is real output from a test run, shortened.)*

---

## Documentation map

| Read this | When you want to … |
|---|---|
| **README.md** (this file) | install, build, run the demo, see what was verified |
| [docs/CODE_TOUR.md](docs/CODE_TOUR.md) | **start reading the code.** A guided order, file by file |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | understand the threads, the data flow, the state machine and the safety design |
| [docs/PROTOCOL.md](docs/PROTOCOL.md) | look up the serial commands, I2C registers, GPIO lines and Modbus registers |
| [docs/SIMULATORS.md](docs/SIMULATORS.md) | use the real Linux simulators (i2c-stub, gpio-sim) and the simulator console |
| [docs/TESTING.md](docs/TESTING.md) | run the tests, see the measured results and their limits |

Every source file also starts with a comment block explaining what it does and why.

---

## 1. Install the tools

**macOS**
```bash
xcode-select --install
brew install cmake ninja pkg-config socat sqlite nlohmann-json spdlog googletest libmodbus
```

**Ubuntu 24.04** (a PC, or a VM: `multipass launch 24.04 --name chamber-vm`)
```bash
sudo apt update
sudo apt install -y build-essential cmake ninja-build pkg-config gdb valgrind socat git \
  nlohmann-json3-dev libspdlog-dev libsqlite3-dev libgtest-dev libmodbus-dev \
  libgpiod-dev gpiod i2c-tools linux-modules-extra-$(uname -r)
```

**Windows (via WSL2)**
Native Windows builds are not supported because the serial port (`common/SerialPort.cpp`), raw console (`app/cli/Console.cpp`), Modbus PLC simulator (`simulator/plc_sim.cpp`), and `socat` PTY scripts rely on POSIX APIs (`termios`, `poll`, POSIX sockets, and PTYs) rather than Win32 APIs.
To run on Windows, install **WSL2** with Ubuntu 24.04 in PowerShell:
```powershell
wsl --install -d Ubuntu-24.04
```
Then open the Ubuntu terminal and follow the **Ubuntu 24.04** instructions above (skipping `linux-modules-extra-$(uname -r)` if using the default fake-file simulators).

> **Note on libgpiod:** Ubuntu 24.04 ships libgpiod **1.6**, and newer distros ship
> **2.x**. The two APIs are different. The code supports both, and CMake picks the
> right one automatically.

VS Code: open the folder and accept the recommended extensions (C/C++, CMake Tools,
CodeLLDB, Remote-SSH). Press **F5** to debug (see `.vscode/launch.json`).

## 2. Build and test

```bash
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure      # 79 unit tests
scripts/acceptance_test.sh build                 # 25 end-to-end checks (~1 min)
```

AddressSanitizer build: add `-DENABLE_ASAN=ON` and use a separate folder, e.g. `-B build-asan`.

## 3. Run it

**Quick start (1 terminal, from `chamber/`):**
```bash
./scripts/run.sh
```
This starts `socat` and `chamber-sim` in the background, launches `chamberctl`, and cleans up on `quit`.

For interactive fault injection (`door open`, `estop press`, `fault ...`) in `chamber-sim`, use **3 terminals** with the same script:
```bash
./scripts/run.sh serial     # terminal 1: virtual serial cable (/tmp/ttyA <-> /tmp/ttyB)
./scripts/run.sh sim        # terminal 2: simulated chamber (chamber-sim)
./scripts/run.sh ctl        # terminal 3: controller CLI (chamberctl)
```

**Manual setup (4 terminals, including optional Modbus PLC):**

```bash
# terminal 1 — a virtual serial cable. It prints two paths, e.g.
#   macOS: /dev/ttys003 and /dev/ttys004     Linux: /dev/pts/3 and /dev/pts/4
socat -d -d pty,raw,echo=0 pty,raw,echo=0

# terminal 2 — the simulated chamber, on the FIRST path
./build/chamber-sim --port /dev/ttys003

# terminal 3 — the facility PLC (optional)
./build/plc-sim                             # Modbus/TCP on port 5020

# terminal 4 — the controller, on the SECOND path
./build/chamberctl --serial /dev/ttys004 --modbus 127.0.0.1:5020
```

Then in terminal 4:
```
login engineer
connect
profile list
start quick-demo          # a 10-minute profile
watch                     # live view; any key returns to the prompt
```
…and in terminal 2, make things happen:
```
door open        door close        estop press      estop release
fault overtemp   fault fan         fault tank       fault heater     fault clear
mute on          mute off          (serial link lost / restored)
```

By default the sensors and GPIO use small **fake files** (`/tmp/chamber-i2c.txt`
and `/tmp/chamber-gpio.*`) that both programs share. That's why the whole system runs
on a Mac. On Linux you can switch to the real kernel simulators with one flag
each; see [docs/SIMULATORS.md](docs/SIMULATORS.md).

## 4. Console commands

| Command | Who | What it does |
|---|---|---|
| `login operator` / `login engineer`, `logout`, `whoami` | anyone | choose a role (no passwords; it is a simulation) |
| `connect` | operator | open serial, I2C, GPIO and Modbus, then run the self-test |
| `selftest` | operator | check that E1–E10 respond; `start` is refused until this passes |
| `profile list`, `profile show <name>` | engineer | list profiles and their steps (`profiles/*.json`) |
| `start <profile>` | operator | pre-check (lock the door, start the fan), then run the steps |
| `status`, `watch` | operator | one-off status, or a live view refreshed every second |
| `pause`, `resume`, `stop`, `abort` | operator | `stop` = end normally (fan purges for 30 s); `abort` = everything off now |
| `set heater\|humidifier <0-100\|off>`, `set compressor <on\|off>`, `set fan <on\|off\|0-100>`, `set lock <on\|off>` | engineer | manual control, **idle only**, never "on" during a fault |
| `alarms`, `ack <id>` / `ack all`, `reset` | operator / engineer for `reset` | list, acknowledge, then clear alarms; `reset` returns ABORTED → IDLE |
| `history`, `history <id>`, `history --last 1h` | operator | tests list, statistics (min/max/avg, out-of-tolerance periods) |
| `export <id> report.csv` | operator | CSV of the 1 Hz data, plus `report.summary.txt` |
| `log --tail 50` | operator | last lines of the event log (`chamberctl.log`, rotating 3 × 5 MB) |
| `quit` | anyone | refused while a test runs (use `stop`/`abort`, or `quit --force`) |

Command-line options: `chamberctl --help`.

## 5. What was verified

Measured in this simulation (Ubuntu 24.04, Debug build). The details and
limitations are in [docs/TESTING.md](docs/TESTING.md).

| Acceptance item | Result |
|---|---|
| Builds with one CMake command; unit tests pass | ✅ Ubuntu: 79/79, zero compiler warnings; macOS: 79/79 unit tests and 25/25 acceptance checks |
| 3-step profile runs to completion; `status`/`watch` stay responsive | ✅ `quick-demo` completed, 600 samples logged |
| Temperature within ±1 °C of the set point | ✅ live hold step: **max 0.44 °C**, 0.08 %RH. Closed-loop tests: 0.07 °C (60 °C), 0.16 °C (10 °C) |
| Door open pauses; E-stop aborts < 100 ms and unlocks | ✅ E-stop **5–9 ms** from press to outputs off across runs (8–9 ms under ASan) |
| Over-temperature and lost serial link raise alarms; reconnect works | ✅ |
| Modbus simulator shows state, values, alarm flag | ✅ (and reconnects on its own) |
| Operator cannot run `set` or profile commands | ✅ |
| `history` and `export` give correct stats and a valid CSV | ✅ |
| AddressSanitizer run with no leaks or errors | ✅ for the acceptance test plus a 2-minute soak; valgrind clean on unit tests. **The full 1-hour soak still has to be run:** `scripts/acceptance_test.sh build-asan --soak 60` |

## 6. Folder layout

```
common/       code shared by app AND simulator: protocol, serial port, I2C bus, GPIO fake
simulator/    chamber-sim (board + thermal model) and plc-sim (Modbus/TCP PLC)
app/
  devices/    IDevice + SerialDevice (E1–E4), I2cDevice (E5–E6), GpioDevice (E7–E10), ModbusLink
  core/       ChamberController (threads), StateMachine, ControlLoop, Alarms, Statistics, Profile
  cli/        CommandLoop (prompt), Permissions (roles), Console, Reports (CSV, summary)
  storage/    Database (SQLite), Config (command line)
  main.cpp    wires it all together
profiles/     test profiles (JSON)
tests/        GoogleTest unit tests
scripts/      run.sh, acceptance_test.sh, setup-i2c-stub.sh, setup-gpio-sim.sh
docs/         the documentation listed above
```

## 7. Resume entry

The project brief includes a resume template. The numbers measured above fill its
placeholders as "±0.5 °C hold, safe state in < 10 ms, 79 unit tests". **Run the
1-hour ASan soak yourself before you claim it.** Keep the "internal R&D / proof of
concept" label: everything here was measured against simulators, not real hardware.
