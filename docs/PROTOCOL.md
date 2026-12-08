# Protocol and register reference

Everything that crosses a link between `chamberctl` and the simulated hardware.
Source of truth in code: `common/Protocol.h`, `common/SensorCodec.h`,
`common/FakeGpio.h` and `app/devices/ModbusLink.h`.

## 1. Serial: chamber controller board (E1–E4)

**Link:** 115200 baud, 8N1, raw mode. With the simulator, this is a socat pty pair.

### Framing

```
$<payload>*<CS>\n
```

| Part | Meaning |
|---|---|
| `$` | start of frame. A `$` in the middle of a frame restarts it (resync) |
| `<payload>` | `<seq> <WORD> <WORD> …`, printable ASCII, max 120 bytes |
| `<seq>` | 0–255, chosen by the master, echoed in the reply |
| `*<CS>` | XOR of all payload bytes, as 2 uppercase hex digits |
| `\n` | end of frame (`\r\n` is accepted) |

Example (these checksums are verified by `tests/protocol_doc_test.cpp`):
```
→ $17 HTR SET 40*2E
← $17 OK*22
→ $18 HTR GET*11
← $18 HTR 40 4.0 OK*6D
```

### Link rules (master side, `SerialDevice::transact`)

- **Timeout:** 150 ms per attempt. **Retries:** 2 (3 attempts in total). Each
  attempt uses a new sequence number.
- **Stale replies:** a reply with the wrong `seq` is the late answer to an older
  request. It's ignored.
- **Link lost:** declared after **2 failed transactions in a row**. The port is
  closed and an alarm is raised, then a reconnect (open + `PING`) is tried every 2 s.
- **After a reconnect:** the master sends `ALL OFF`, because the outputs are unknown.

### Commands

| Request | Reply | Device / meaning |
|---|---|---|
| `PING` | `PONG <name> <version>` | handshake |
| `ALL OFF` | `OK` | everything off in **one** frame (E-stop / abort path) |
| `HTR SET <0-100>` | `OK` | E1 heater power % |
| `HTR OFF` | `OK` | |
| `HTR GET` | `HTR <pct> <amps> <OK\|FAULT>` | `FAULT` = element broken (current 0) |
| `CMP ON` / `CMP OFF` | `OK` | E2 compressor (the master enforces the 3-min min off-time) |
| `CMP GET` | `CMP <RUN\|STOP>` | |
| `HUM SET <0-100>` / `HUM OFF` | `OK` | E3 humidifier output % |
| `HUM GET` | `HUM <pct> <OK\|EMPTY>` | `EMPTY` = water tank empty |
| `FAN ON` / `FAN OFF` | `OK` | E4 circulation fan |
| `FAN SPD <0-100>` | `OK` | speed % |
| `FAN GET` | `FAN <ON\|OFF> <speed> <rpm>` | RPM 0 while ON = fan stopped |
| anything malformed | `ERR bad-arg` / `ERR unknown-command` | |

## 2. I2C: sensors (E5, E6)

Read with SMBus **read word data** (16-bit register).

| Device | Address | Register | Encoding |
|---|---|---|---|
| E5 air temperature (TMP102-style) | `0x48` | `0x00` | 12-bit two's complement, left-justified; **0.0625 °C/LSB**. `0x1E00` = 30.0 °C |
| E6 humidity (HDC1080-style) | `0x40` | `0x01` | unsigned 16-bit; **%RH = raw / 65536 × 100** |

**A reading is treated as a failed sensor when:**
- the bus read fails (the chip doesn't ACK)
- the temperature is outside −55…150 °C. The simulator's "sensor fault" writes
  `0x8000`, which decodes to −128 °C
- the humidity is raw `0xFFFF`

**Byte order:** SMBus words are little-endian on the bus, while the real TMP102 and
HDC1080 send MSB first. The simulated chips store the word as-is, so no swap is
needed here. **A driver for the real parts must swap the two bytes.**

**Fake backend file** (`file:/tmp/chamber-i2c.txt`), with one register per line,
rewritten atomically by the simulator 10 times a second:
```
0x40 0x01 0xb333
0x48 0x00 0x2d00
```

## 3. GPIO (E7–E10)

| Line | Device | Direction | 1 means |
|---|---|---|---|
| 0 | E7 door switch | input | door **open** |
| 1 | E9 E-stop | input | **pressed** |
| 2 | E8 door lock | output | locked |
| 3 | E10 green | output | test running |
| 4 | E10 amber | output | test paused |
| 5 | E10 red | output | an alarm is active or not yet acknowledged, or E-stop pressed |

Inputs are polled every **10 ms**. *(A real E-stop is wired normally-closed, so a
cut wire also stops the machine. The simulation uses "1 = pressed" because it's
easier to read.)*

**Fake backend** (`file:/tmp/chamber-gpio`). It uses two files, so the two programs
never write the same file:
```
/tmp/chamber-gpio.in    (chamber-sim writes)   door=0  estop=0  changed_ms=<epoch ms>
/tmp/chamber-gpio.out   (chamberctl writes)    lock=1  green=1  amber=0  red=0
```
`changed_ms` is when the simulator flipped an input. With it, `chamberctl` reports
the **whole** E-stop chain (press → poll → queue → serial) in milliseconds.

## 4. Modbus/TCP: facility PLC

`chamberctl` is the **client**. Once a second it writes holding registers 0–9
(function code 16) to unit id 1. A failed write raises a *warning* and reconnects
every 5 s.

| Reg | Meaning | Encoding |
|---|---|---|
| 0 | run state | 0 Idle, 1 PreCheck, 2 Running, 3 Paused, 4 Completed, 5 Stopped, 6 Aborted |
| 1 | step number | 1-based, 0 = none |
| 2 | temperature set point | °C × 10, signed int16 |
| 3 | temperature actual | °C × 10, signed int16 |
| 4 | humidity set point | %RH × 10 |
| 5 | humidity actual | %RH × 10 |
| 6 | alarm flag | 1 = any alarm active or unacknowledged |
| 7 | active alarm count | |
| 8 | heartbeat | +1 per write, so the PLC can detect a frozen controller |
| 9 | door open | 0/1 |

`scripts/plc_sim.py` prints these registers decoded, and flags `STALE` if the
heartbeat stops changing.
