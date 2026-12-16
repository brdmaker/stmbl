#!/bin/sh
# Hand the Zynq's PS CAN controllers from the kernel's xilinx_can driver
# (SocketCAN: can0, can1, candump) to stmblcan zcan=, and back. The device
# tree stays as it is (&can0, &can1 okay, xilinx_can bound at boot).
#
#   sudo ./zcan_takeover.sh take   [can0 can1]   before LinuxCNC
#   sudo ./zcan_takeover.sh give   [can0 can1]   after it
#   ./zcan_takeover.sh status
#
# take: the interface down, then the controller unbound from xilinx_can:
# nothing in the kernel touches its registers or its interrupt any more,
# and stmblcan maps them through /dev/mem. The kernel may switch the
# controller's clocks off on the way; stmblcan switches them on again in
# the SLCR before its first register access.
# give: bound to xilinx_can again (can0/can1 come back, down: bring them up
# with ip link set canN up type can bitrate ...).
set -e
cmd=${1:-status}
shift || true
names=${*:-can0 can1}
plat=/sys/bus/platform
drvdir=$plat/drivers/xilinx_can

dev_of() {  # can0 -> e0008000.can
  case "$1" in
    can0) echo e0008000.can ;;
    can1) echo e0009000.can ;;
    *) echo "$1: can0 or can1" >&2; exit 1 ;;
  esac
}

drv() {
  l=$(readlink "$plat/devices/$1/driver" 2>/dev/null) || true
  if [ -n "$l" ]; then basename "$l"; else echo none; fi
}

case "$cmd" in
take)
  for n in $names; do
    d=$(dev_of "$n")
    [ -e "$plat/devices/$d" ] || { echo "$d: no such device (&$n not okay in the device tree?)" >&2; exit 1; }
    if [ "$(drv "$d")" = xilinx_can ]; then
      for i in "$plat/devices/$d"/net/*; do [ -e "$i" ] && ip link set "$(basename "$i")" down || true; done
      echo "$d" > "$drvdir/unbind"
    fi
    echo "$n ($d): $(drv "$d") (stmblcan zcan=$n)"
  done
  ;;
give)
  for n in $names; do
    d=$(dev_of "$n")
    [ "$(drv "$d")" = none ] && echo "$d" > "$drvdir/bind"
    echo "$n ($d): $(drv "$d")"
  done
  ;;
status)
  for n in $names; do
    d=$(dev_of "$n")
    echo "$n ($d): $(drv "$d")"
  done
  ;;
*)
  echo "usage: $0 take|give|status [can0 can1]" >&2
  exit 1
  ;;
esac
