#!/usr/bin/env python3
"""
plc_sim.py - a tiny "facility PLC" for the chamber project.

It is a Modbus/TCP server (pymodbus) holding 100 registers. chamberctl
writes registers 0..9 once a second; this script prints them decoded, so you
can see exactly what the building system would receive.

    pip3 install pymodbus
    python3 scripts/plc_sim.py              # listens on 0.0.0.0:5020
    python3 scripts/plc_sim.py --port 5021

Register map: see app/devices/ModbusLink.h or docs/PROTOCOL.md.
(The pymodbus web simulator, `pymodbus.simulator`, works too; this script
just needs no JSON config and shows the values decoded.)
"""
import argparse
import threading
import time

from pymodbus.datastore import ModbusSequentialDataBlock, ModbusServerContext
from pymodbus.server import StartTcpServer

# pymodbus renamed "slave" to "device" in 3.10. Support both.
try:
    from pymodbus.datastore import ModbusDeviceContext as DeviceContext
    NEW_API = True
except ImportError:
    from pymodbus.datastore import ModbusSlaveContext as DeviceContext
    NEW_API = False

STATES = ["IDLE", "PRECHECK", "RUN", "PAUSED", "COMPLETED", "STOPPED", "ABORTED"]


def signed(v):
    """Registers are unsigned 16-bit; temperatures are sent as int16 x10."""
    return v - 65536 if v >= 32768 else v


def read_registers(client):
    """Reads registers 0..9 back over Modbus. Works on old and new pymodbus."""
    try:
        rr = client.read_holding_registers(0, count=10, device_id=1)   # pymodbus >= 3.10
    except TypeError:
        rr = client.read_holding_registers(0, count=10, slave=1)       # older 3.x
    return None if rr.isError() else rr.registers


def printer(port, every):
    # Reading through a Modbus client (like a real SCADA would) keeps this
    # script independent of pymodbus' internal datastore API, which changes
    # between versions.
    from pymodbus.client import ModbusTcpClient
    time.sleep(1.0)
    client = ModbusTcpClient("127.0.0.1", port=port)
    last_heartbeat = None
    while True:
        time.sleep(every)
        if not client.connected:
            client.connect()
        try:
            r = read_registers(client)
        except Exception as e:  # noqa: BLE001 - keep printing whatever happens
            print(f"PLC  read error: {e}", flush=True)
            continue
        if r is None:
            continue
        alive = "alive" if r[8] != last_heartbeat else "STALE (no writes)"
        last_heartbeat = r[8]
        state = STATES[r[0]] if r[0] < len(STATES) else f"?{r[0]}"
        print(f"PLC  state={state:<9} step={r[1]}  "
              f"T={signed(r[3]) / 10:6.1f} C (sp {signed(r[2]) / 10:6.1f})  "
              f"RH={r[5] / 10:5.1f} % (sp {r[4] / 10:5.1f})  "
              f"alarm={r[6]} active={r[7]} door_open={r[9]}  heartbeat={r[8]} {alive}",
              flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=5020)
    ap.add_argument("--every", type=float, default=2.0, help="print interval in seconds")
    args = ap.parse_args()

    block = ModbusSequentialDataBlock(1, [0] * 100)   # pymodbus convention: start at 1
    device = DeviceContext(hr=block)
    if NEW_API:
        context = ModbusServerContext(devices=device, single=True)
    else:
        context = ModbusServerContext(slaves=device, single=True)

    threading.Thread(target=printer, args=(args.port, args.every), daemon=True).start()
    print(f"PLC simulator listening on {args.host}:{args.port} (Ctrl-C to stop)", flush=True)
    StartTcpServer(context=context, address=(args.host, args.port))


if __name__ == "__main__":
    main()
