#!/usr/bin/env bash
# =============================================================================
# setup-gpio-sim.sh — create a simulated 6-line GPIO chip (Linux only).
#
#   sudo scripts/setup-gpio-sim.sh          # create, print chip + sysfs dir
#   sudo scripts/setup-gpio-sim.sh remove   # tear down
#
# gpio-sim (kernel >= 5.17) makes a GPIO chip that behaves like real
# hardware for libgpiod. It is configured through configfs:
#
#   line 0 door switch (input)    line 3 green light (output)
#   line 1 E-stop      (input)    line 4 amber light (output)
#   line 2 door lock   (output)   line 5 red light   (output)
#
# Inputs are "pressed" by writing pull-up/pull-down into sysfs; chamber-sim
# does that for you when started with --gpio sysfs:<dir> (needs sudo).
# See https://docs.kernel.org/admin-guide/gpio/gpio-sim.html
# =============================================================================
set -euo pipefail
[[ $(uname) == Linux ]] || { echo "gpio-sim needs Linux (use the Ubuntu VM)"; exit 1; }
[[ $EUID -eq 0 ]] || { echo "run with sudo"; exit 1; }

CFG=/sys/kernel/config/gpio-sim/chamber
NAMES=(door estop lock green amber red)

if [[ "${1:-}" == "remove" ]]; then
  [[ -d $CFG ]] || { echo "nothing to remove"; exit 0; }
  echo 0 > "$CFG/live"
  for i in "${!NAMES[@]}"; do rmdir "$CFG/bank0/line$i" 2>/dev/null || true; done
  rmdir "$CFG/bank0" "$CFG"
  echo "gpio-sim chip removed"
  exit 0
fi

modprobe gpio-sim
mountpoint -q /sys/kernel/config || mount -t configfs none /sys/kernel/config

if [[ ! -d $CFG ]]; then
  mkdir -p "$CFG/bank0"
  echo 6 > "$CFG/bank0/num_lines"
  echo "chamber" > "$CFG/bank0/label"
  for i in "${!NAMES[@]}"; do
    mkdir -p "$CFG/bank0/line$i"
    echo "${NAMES[$i]}" > "$CFG/bank0/line$i/name"
  done
  echo 1 > "$CFG/live"
fi

CHIP=$(cat "$CFG/bank0/chip_name")      # e.g. gpiochip1
DEVNAME=$(cat "$CFG/dev_name")          # e.g. gpio-sim.0
SYSFS="/sys/devices/platform/$DEVNAME/$CHIP"
chmod a+rw "/dev/$CHIP"

echo "simulated GPIO chip: /dev/$CHIP   (sysfs: $SYSFS)"
echo
echo "  sudo ./build/chamber-sim --port <first path> --gpio sysfs:$SYSFS"
echo "  ./build/chamberctl --serial <second path> --gpio $CHIP"
echo
echo "check it:  gpioinfo $CHIP"
echo "flip the door by hand:  echo pull-up | sudo tee $SYSFS/sim_gpio0/pull"
