#!/usr/bin/env bash
# =============================================================================
# setup-i2c-stub.sh — create the two simulated I2C sensor chips (Linux only).
#
#   sudo scripts/setup-i2c-stub.sh          # load and print the bus device
#   sudo scripts/setup-i2c-stub.sh remove   # unload
#
# i2c-stub is a kernel module that pretends to be I2C chips at the addresses
# you give it. Every register simply stores what was last written:
#   chamber-sim WRITES the temperature/humidity registers (--i2c /dev/i2c-N)
#   chamberctl  READS them                                (--i2c /dev/i2c-N)
# 0x48 = E5 temperature (TMP102-style), 0x40 = E6 humidity (HDC1080-style).
# =============================================================================
set -euo pipefail
[[ $(uname) == Linux ]] || { echo "i2c-stub needs Linux (use the Ubuntu VM)"; exit 1; }
[[ $EUID -eq 0 ]] || { echo "run with sudo"; exit 1; }

if [[ "${1:-}" == "remove" ]]; then
  modprobe -r i2c-stub && echo "i2c-stub removed"
  exit 0
fi

modprobe i2c-dev
if ! lsmod | grep -q '^i2c_stub'; then
  # linux-modules-extra-$(uname -r) contains i2c-stub on Ubuntu
  modprobe i2c-stub chip_addr=0x48,0x40 || {
    echo "cannot load i2c-stub: sudo apt install linux-modules-extra-\$(uname -r)"; exit 1; }
fi

BUS=$(i2cdetect -l | awk -F'\t' '/stub/ {print $1; exit}')
[[ -n "$BUS" ]] || { echo "i2c-stub loaded but no bus found (i2cdetect -l)"; exit 1; }
DEV="/dev/$BUS"
chmod a+rw "$DEV"     # so chamberctl / chamber-sim can run without sudo

echo "simulated sensors on $DEV  (addresses 0x48 and 0x40)"
echo
echo "  ./build/chamber-sim --port <first socat path> --i2c $DEV"
echo "  ./build/chamberctl  --serial <second path>    --i2c $DEV"
echo
echo "manual peek / poke:"
echo "  i2cget -y ${BUS#i2c-} 0x48 0x00 w      # raw temperature word"
echo "  i2cset -y ${BUS#i2c-} 0x48 0x00 0x5f00 w   # force 95 C (over-temperature)"
