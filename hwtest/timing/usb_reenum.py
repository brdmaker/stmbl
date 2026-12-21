#!/usr/bin/env python3
"""USB console after re-enumerations: N rounds (30) of: the port closed for
0, 5 or 30 s (the drive keeps writing; the ring fills and a transfer stays
armed), then nothing, a deconfigure/configure (sysfs authorized 0/1) or a
real port reset (USBDEVFS_RESET), then open the port and ask `about`.
A console that doesn't answer, and not 3 s later either, fails; so does a
USB heal during the rounds (the drive's `about` count).

Before the fix (DEBUGNOTES 2026-10-29 "USB console stops sending", update
2026-12-16) the second round already left it dead for good: ST's driver
kept the armed IN transfer and its FIFO's packets through a deconfigure
and a bus reset, and the next transfer was armed on top of them.
LinuxCNC and halrun may run; nothing moves. Needs sudo -n (sysfs, usbfs).
    hwtest/timing/usb_reenum.py [N [SEED]]
"""
import fcntl, os, random, sys, time
import serial

P = "/dev/serial/by-id/usb-STMicroelectronics_STMBL_Virtual_ComPort_206E35A05631-if00"
for p in sorted(os.listdir("/dev/serial/by-id")) if os.path.isdir("/dev/serial/by-id") else []:
    if "STMBL" in p:
        P = os.path.join("/dev/serial/by-id", p)


def usbdev():
    tty = os.path.basename(os.path.realpath(P))
    return os.path.realpath("/sys/class/tty/%s/device/.." % tty)


def deconfigure():
    a = os.path.join(usbdev(), "authorized")
    return os.system("sudo -n sh -c 'echo 0 > %s; sleep 1; echo 1 > %s'" % (a, a)) == 0


def port_reset():
    d = usbdev()
    bus, num = int(open(d + "/busnum").read()), int(open(d + "/devnum").read())
    py = ("import fcntl,os\nfd=os.open('/dev/bus/usb/%03d/%03d',os.O_WRONLY)\n"
          "try: fcntl.ioctl(fd, 0x5514, 0)\nexcept OSError: pass\n" % (bus, num))
    return os.system("sudo -n python3 -c \"%s\"" % py) == 0


def ask(t=3.0):
    for _ in range(40):
        try:
            s = serial.Serial(P, 115200, timeout=0.1)
            break
        except Exception:
            time.sleep(0.5)
    else:
        return False
    s.write(b"\n")  # end a half line: ModemManager probes a new device with AT...\r
    time.sleep(0.2)
    s.read(100000)
    s.write(b"about\n")
    b, t0 = b"", time.time()
    while time.time() - t0 < t:
        b += s.read(4096)
        if b"STMBL v" in b:
            break
    s.close()
    return b"STMBL v" in b


def healed():
    """The drive's USB heal count (`about`), or None."""
    import re
    for _ in range(3):
        for _ in range(40):
            try:
                s = serial.Serial(P, 115200, timeout=0.1)
                break
            except Exception:
                time.sleep(0.5)
        else:
            return None
        s.write(b"\n")
        time.sleep(0.2)
        s.read(100000)
        s.write(b"about\n")
        b, t0 = b"", time.time()
        while time.time() - t0 < 3 and b"healed:" not in b:
            b += s.read(4096)
        b += s.read(4096)
        s.close()
        m = re.search(rb"usb tx stalls healed: (\d+)", b)
        if m:
            return int(m.group(1))
    return None


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 30
    random.seed(int(sys.argv[2]) if len(sys.argv) > 2 else 1)
    if not ask():
        print("not ok - the console doesn't answer at the start")
        return 2
    late = 0
    h0 = healed()
    for k in range(1, n + 1):
        closed = random.choice([0, 5, 30])
        how = random.choice(["none", "deconfigure", "deconfigure", "port reset"])
        time.sleep(closed)
        if how == "deconfigure":
            deconfigure()
        elif how == "port reset":
            port_reset()
        if how != "none":
            time.sleep(3.0)  # the new device answers 1.2-1.7 s after (udev, ModemManager's probe)
        ok = ask()
        late_now = False
        if not ok:
            time.sleep(3.0)
            ok = ask()
            late_now = ok
            late += ok
        first = ok and not late_now
        print("%s %d - closed %d s, %s%s" % ("ok" if ok else "not ok", k, closed, how,
                                          "" if first else (": answered only 3 s later" if ok else ": the console stays silent")),
              flush=True)
        if not ok:
            return 1
    print("# %d rounds, %d answered only on the second try" % (n, late))
    # no heal during it either: the heal took a deconfigured device's stopped
    # transfer for a lost one and sent it again, 3-7 times in 10 rounds
    # (2026-12-21; fixed: the CDC SOF handler waits for the configuration)
    h1 = healed()
    if h0 is None or h1 is None:
        print("not ok - no heal count from `about`")
        return 1
    print("%s - USB heals during the rounds: %d" % ("ok" if h1 == h0 else "not ok", h1 - h0))
    return 0 if h1 == h0 else 1


if __name__ == "__main__":
    sys.exit(main())
