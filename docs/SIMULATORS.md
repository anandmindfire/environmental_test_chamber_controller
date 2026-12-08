# Simulators

The project needs no hardware. There are two ways to simulate it:

| Mode | Works on | Sensors (I2C) | Door / E-stop / lights (GPIO) |
|---|---|---|---|
| **Fake files** (default) | macOS, Linux | `file:/tmp/chamber-i2c.txt` | `file:/tmp/chamber-gpio` |
| **Kernel simulators** | Linux only (a real kernel, e.g. an Ubuntu VM) | **i2c-stub** → `/dev/i2c-N` | **gpio-sim** + libgpiod → `gpiochipN` |

The **same C++ code** reads and converts the registers in both modes. Only the
lowest layer changes (`common/I2cBus.h`, `app/devices/GpioDevice.cpp`).
Serial (socat) and Modbus (`plc_sim.py`) work the same everywhere.

## 1. chamber-sim: what it is and how to drive it

`chamber-sim` plays the whole chamber:

1. **The controller board.** It answers the serial protocol for E1–E4.
2. **Physics.** A thermal model (`simulator/thermal_model.h`) runs at 10 Hz. It
   heats about 15 °C/min at full power, holds 60 °C at roughly 60 % heater, and
   leaks heat much faster with the door open.
   It's faster than a real chamber on purpose, so demos take minutes, not hours.
3. **Sensors.** It writes the temperature and humidity into the I2C registers.
4. **Panel.** You type commands to press buttons and break things:

| Command | Effect | What `chamberctl` should do |
|---|---|---|
| `status` | show air, outputs, door/lock/lights, faults | |
| `door open` / `door close` | E7 | pause; resume needs the door closed + `ack` |
| `estop press` / `estop release` | E9 | abort within 100 ms, door unlocked, red light |
| `fault overtemp` | sensor reads 95 °C | fault → outputs off / test aborted |
| `fault sensor` | temperature register invalid | "temperature sensor failed" fault |
| `fault heater` | heater gives no heat, reports FAULT | heater fault → abort |
| `fault fan` | fan RPM 0 | after 3 s: "fan stopped" → abort |
| `fault tank` | humidifier tank EMPTY | pause (if the step uses humidity) |
| `fault <name> off`, `fault clear` | remove one / all faults | the alarm clears; `ack` + `reset` |
| `mute on` / `mute off` | stop / resume answering serial | "serial link lost" → abort; auto-reconnect |
| `temp 70` | force the air temperature | |

Options: `--port <pty>` (required), `--i2c`, `--gpio`, `--ambient 22`, `--verbose`
(prints every serial frame).

## 2. Serial: socat

```bash
socat -d -d pty,raw,echo=0 pty,raw,echo=0
```
It prints two device paths. `chamber-sim --port` gets the first one, and
`chamberctl --serial` gets the second. Fixed names are handy in scripts:
```bash
socat pty,raw,echo=0,link=/tmp/ttyA pty,raw,echo=0,link=/tmp/ttyB
```

## 3. Modbus: plc_sim.py

```bash
python3 scripts/plc_sim.py              # port 5020
./build/chamberctl --serial … --modbus 127.0.0.1:5020
```
It prints a decoded line every 2 s:
```
PLC  state=RUN  step=1  T= 26.4 C (sp 28.0)  RH= 48.7 % (sp 50.0)  alarm=1 active=0 door_open=0  heartbeat=7 alive
```
The script works with pymodbus 3.x both before and after the 3.10 "slave → device"
rename, and it reads values back over Modbus instead of using pymodbus internals.
Tested here with pymodbus **3.16.2**. The pymodbus web simulator
(`pymodbus.simulator`) also works, but needs its own JSON configuration.

## 4. Linux kernel simulators (day 4 of the plan)

Docker and OrbStack kernels usually lack these modules. Use a real Linux PC or a VM:
```bash
multipass launch 24.04 --name chamber-vm --cpus 2 --memory 4G --disk 20G
multipass shell chamber-vm         # then install the Ubuntu packages from the README
```
From a Mac, open the VM folder in VS Code with **Remote-SSH**
(the IP comes from `multipass info chamber-vm`).

### I2C: i2c-stub

```bash
sudo scripts/setup-i2c-stub.sh        # prints the bus, e.g. /dev/i2c-1
./build/chamber-sim --port /tmp/ttyA --i2c /dev/i2c-1
./build/chamberctl  --serial /tmp/ttyB --i2c /dev/i2c-1
```
i2c-stub creates fake chips at 0x48 and 0x40 whose registers just store what was
written. You can poke them by hand. For example, to force 95 °C (over-temperature):
```bash
i2cset -y 1 0x48 0x00 0x5f00 w
```
(The simulator overwrites the value within 100 ms. To keep it, use `fault overtemp`
in the simulator instead.)

### GPIO: gpio-sim

```bash
sudo scripts/setup-gpio-sim.sh        # prints e.g. /dev/gpiochip1 and its sysfs dir
sudo ./build/chamber-sim --port /tmp/ttyA --gpio sysfs:/sys/devices/platform/gpio-sim.0/gpiochip1
./build/chamberctl --serial /tmp/ttyB --gpio gpiochip1
gpioinfo gpiochip1                    # shows "chamberctl" holding the 6 lines
```
In this mode the simulator's `door` and `estop` commands write `pull-up` or
`pull-down` into gpio-sim's sysfs files (this needs root), and `status` reads back
the lock and light outputs that chamberctl drives.

Teardown: `sudo scripts/setup-gpio-sim.sh remove`, `sudo scripts/setup-i2c-stub.sh remove`.

> **Honest status:** the kernel-simulator paths (`LinuxI2cBus`, the libgpiod
> backends, both setup scripts, `SysfsSimGpio`) compile cleanly against libgpiod
> 1.6. They could **not be run** in the environment this project was built in,
> because it can't load kernel modules. The libgpiod **v2** branch is written from
> the libgpiod 2 API and has not been compiled. Expect to debug small issues here
> on day 4; the fake-file mode, which is fully tested, is your reference behaviour.
