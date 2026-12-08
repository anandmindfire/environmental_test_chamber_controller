# Architecture

This page explains **how the parts fit together and why they were designed that way**.
For a file-by-file reading order, see [CODE_TOUR.md](CODE_TOUR.md).

## 1. The big picture

```mermaid
flowchart LR
  subgraph chamberctl
    CLI[CommandLoop<br/>console thread] -->|"call(): job + promise"| Q[(EventQueue)]
    SAFE[safety thread<br/>polls GPIO every 10 ms] -->|pushUrgent| Q
    Q --> CTL[ChamberController<br/>controller thread]
    CTL --> SM[StateMachine] & CL[ControlLoop] & AL[AlarmManager]
    CTL --> DB[(SQLite)]
    CTL -->|Snapshot copy| CLI
    CTL --> SER[SerialDevice] & I2C[I2cDevice] & GPIO[GpioDevice] & MB[ModbusLink]
    SAFE --> GPIO
  end
  SER <-->|"pty pair (socat)"| SIM[chamber-sim<br/>board + physics]
  SIM -->|writes registers| I2CF[(I2C: file or i2c-stub)]
  I2C --> I2CF
  SIM <-->|door/E-stop in, lock/lights out| GPIOF[(GPIO: files or gpio-sim)]
  GPIO <--> GPIOF
  MB -->|Modbus/TCP FC16| PLC[plc_sim.py]
```

Commands flow **down**: console → controller → devices.
Readings and events flow **back up** as queued jobs and snapshot copies.

## 2. Threads: one owner for the hardware

The most important rule in the code:

> **Only the controller thread touches serial, I2C, Modbus, the state machine,
> the alarms and the control loop.**

| Thread | Does | Never does |
|---|---|---|
| **console** (`main`) | reads a line, checks the role, calls a controller method, prints the reply | touch hardware or controller state |
| **controller** | runs queued jobs; once a second runs `tick()`: read → check → control → log → publish | block forever. Every I/O call has a timeout |
| **safety** | polls the door and E-stop inputs every 10 ms; on E-stop, unlocks the door and lights red at once | talk to the serial board or change the state machine |

**Why?** With a single owner, the state machine, alarm list and control loop need
**no locks at all**. There's no chance of two threads half-updating a test.
The only shared things are small and explicit:

- `EventQueue` (a mutex plus a condition variable), used to hand work to the controller.
- `Snapshot` (behind a mutex), a *copy* of the state. `status` and `watch` read it
  without waiting for hardware. That's why the console stays responsive even
  when the serial link is timing out.
- `GpioDevice` has its own mutex, because the safety thread also uses it.
- `Database` has its own mutex, because the console runs `history` queries while
  the controller inserts samples.

### How a command travels

```mermaid
sequenceDiagram
  participant C as console thread
  participant Q as EventQueue
  participant T as controller thread
  participant B as chamber board
  C->>Q: pause() → call(lambda) → push(job)
  Note over C: waits on std::future (max 10 s)
  Q->>T: popUntil(next tick) returns the job
  T->>B: HTR OFF, HUM OFF, CMP OFF …
  B-->>T: OK
  T-->>C: promise.set_value("PAUSED …")
  C->>C: print reply
```

`ChamberController::call()` is the whole mechanism, in about 15 lines.

### The 1-second tick

```
tick():
  maintainLinks()    reconnect serial every 2 s, Modbus every 5 s, if they are down
  readSensors()      E5 temperature, E6 humidity (I2C)
  readBoard()        E1–E4 status (4 serial GETs); declares "link lost" after 2 failures
  checkConditions()  raw readings → raise / clear alarms
  runTest()          state machine step clock + control loop → outputs
  updateLights()     green / amber / red
  logSample()        one row into SQLite
  publishModbus()    10 holding registers to the PLC
  publishSnapshot()  copy for status/watch
```

## 3. The test state machine

```mermaid
stateDiagram-v2
  [*] --> Idle
  Idle --> PreCheck: start
  PreCheck --> Running: fan turning, door locked, sensors OK
  PreCheck --> Aborted: timeout 10 s / door opened
  Running --> Paused: pause / door open / tank empty
  Paused --> Running: resume (door closed + alarms acked)
  Running --> Completed: last step done
  Running --> Stopped: stop
  Paused --> Stopped: stop
  PreCheck --> Aborted: abort / fault / E-stop
  Running --> Aborted: abort / fault / E-stop
  Paused --> Aborted: abort / fault / E-stop
  Completed --> PreCheck: start
  Stopped --> PreCheck: start
  Completed --> Idle: reset
  Stopped --> Idle: reset
  Aborted --> Idle: reset (engineer, alarms acked + cleared)
```

`StateMachine` is pure logic, with no hardware and no clock of its own. The
controller tells it how much time passed (`advance(dt)`). That makes it fully
unit-testable: a 3-hour profile can be "run" in microseconds.

**Set points.** In a RAMP or COOL step, the set point moves in a straight line from
where the step started to the target. A HOLD step uses the target. The first ramp
starts from the measured temperature; every later step starts from the previous
step's target, so the curve is smooth and repeatable.

## 4. Control

Each tick, `ControlLoop::update()` computes outputs from the set points and the measurements:

| Output | Method |
|---|---|
| heater % | **PI controller** + **feed-forward** on the set point slope |
| compressor | on/off with **hysteresis**: on at > sp + 1.0 °C (or when the target is below ambient), off at < sp + 0.2 °C |
| humidifier % | PI controller (off when the step's `target_rh` is 0) |

- **Anti-windup.** While the output is pinned at 0 % or 100 %, the integral stops
  growing. Otherwise it would cause a large overshoot later.
- **Feed-forward.** During a ramp, the PI alone lags behind and winds up its
  integral, so it overshoots when the ramp ends. This was **measured** in a live
  run: 1.19 °C over the target. Adding "the heater power the slope needs"
  (`heaterKff`) brought it down to 0.44 °C. A unit test
  (`ClosedLoop.FastRampDoesNotOvershootIntoHold`) reproduces the problem when the
  term is switched off.
- **Compressor guard.** Every compressor start (automatic or manual) goes through
  `CompressorGuard`, which enforces the 3-minute minimum off-time. At connect we
  don't know when it last ran, so we assume "just now". This is conservative and
  only delays the first cooling.

Commands are sent **only when the desired value differs from what the board
reports**. If a command gets lost, it is simply re-sent on the next tick.

## 5. Alarms and safety

Each alarm has two independent flags: **active** (the condition is true now) and
**acknowledged** (a person typed `ack`). It disappears only after it is *both*
acknowledged *and* cleared, and someone types `reset`. A one-second glitch can
therefore never go unnoticed.

| Severity | Alarms | Reaction |
|---|---|---|
| **Fault** | over/under-temperature, sensor failed, heater fault, fan stopped, serial or GPIO link lost, E-stop | everything off, test **aborted**, door unlocked |
| **Pause** | door opened, tank empty (only if the step uses humidity) | heater, humidifier and compressor off; fan keeps running; test **paused**; door unlocked |
| **Warning** | Modbus link lost | message only, so testing continues |

Safety decisions, and the reasons behind them:

1. **E-stop takes the fastest path.** The safety thread unlocks the door and lights
   red *itself* (local GPIO takes microseconds). It then pushes an *urgent* job to
   the front of the queue. The controller sends a single `ALL OFF` frame rather
   than four separate commands. Measured: **5–9 ms** from the press to outputs off.
2. **Unknown means off.** After a lost serial link reconnects, the controller sends
   `ALL OFF`. While the link was down, the "off" command could not reach the board,
   so the board might still be heating. *(This was found as a bug during the live
   tests and then fixed.)*
3. **You can't switch things on during a fault.** Manual `set` accepts only `off`
   while a fault is active. *(This was also found during the live tests.)*
4. **Stopping never needs privileges.** Operators may `abort`. Only `reset`, which
   returns an aborted chamber to service, needs an engineer.
5. **Quitting is safe.** `quit` is refused while a test runs. Ctrl-C ends the
   prompt *normally*, so the destructors still switch everything off, unlock the
   door and mark the test aborted.

**Limitation (be aware):** while the serial link is completely dead, each tick
spends up to about 450 ms waiting for timeouts. During that time an E-stop job
waits in the queue. The local GPIO reaction (unlock + red) still happens
immediately, but the serial "off" can't reach the board anyway. A real product
would also use a **hardwired** E-stop relay. Software is never the only safety
layer.

## 6. Hardware abstraction (`IDevice`)

Every link implements `IDevice` (`open`, `close`, `isOpen`, `selfTest`, `name`,
`describe`), so `connect` and `selftest` work with all of them in one loop. Behind
each device, the backend is chosen **by a string on the command line**:

| Device | Fake (default, any OS) | Real |
|---|---|---|
| `I2cDevice` | `--i2c file:/tmp/chamber-i2c.txt` | `--i2c /dev/i2c-N` (i2c-stub or real chips) |
| `GpioDevice` | `--gpio file:/tmp/chamber-gpio` | `--gpio gpiochipN` (gpio-sim or real pins; libgpiod v1 or v2) |
| `SerialDevice` | a socat pty | a USB-serial port; same code |
| `ModbusLink` | `plc_sim.py` | a real PLC; same code |

The control logic never knows which backend it's using. Moving to real hardware
changes only the flags, plus the byte order of real TMP102/HDC1080 chips; see
[PROTOCOL.md](PROTOCOL.md).

## 7. Data

- **SQLite** (`chamber.db`, WAL mode). The `tests` table holds one row per run
  (profile, start/end, result, tolerances). The `samples` table holds one row per
  second (set points, readings, outputs, paused flag). Idle samples are logged too,
  with `test_id = NULL`.
- **Statistics** judge only **HOLD** samples that were not paused. During ramps the
  air always lags the moving set point, and during a pause (e.g. door open) it's
  expected to drift.
- **Event log**: spdlog, rotating `chamberctl.log` (3 × 5 MB). It records every
  command, reply, state change, alarm and serial error. Add `--verbose` to see
  every serial frame.
