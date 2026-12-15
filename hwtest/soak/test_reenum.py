#!/usr/bin/env python3
"""The soak's USB stall recovery on the real drive (DEBUGNOTES 2026-10-29
"USB console stops sending", 2026-12-14). A stall can't be made on demand,
so the first answer is taken away: the console must re-enumerate the drive's
USB device (sysfs authorized 0/1, sudo), reopen the port, send the command
again and get its answer; usb_reenum recorded; the cap stops a second one.
The drive's USB console, no LinuxCNC needed; the drive does not reboot.
    hwtest/soak/test_reenum.py
"""
import os, re, sys, io
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import soak

port = soak.stmbl_usb()
con = soak.DriveConsole(port, io.StringIO())
assert con.open(wait=10), "no console on %s" % port
fails = 0
def ok(c, name):
    global fails
    fails += not c
    print("%s - reenum: %s" % ("ok" if c else "not ok", name))

ok(con.usb_device() is not None, "the port's USB device found in sysfs (%s)" % con.usb_device())
up0 = re.search(r"up (\S+)", "\n".join(con.command("uptime")))
events = []
con.on_reenum = events.append
real = con._command
def lose_first(cmd, quiet=0.25, total=5.0):
    con._command = real
    raise soak.ConsoleError("no answer to %r" % cmd)
con._command = lose_first
con.reenum_left = 1
out = con.command("about", quiet=0.4)
ok(any(l.startswith("STMBL") for l in out), "the command answered after the re-enumeration")
ok(len(events) == 1 and "re-enumerated" in events[0] and "failed" not in events[0], "usb_reenum recorded: %s" % events)
ok(con.reenum_left == 0, "one of the cap used")
up1 = re.search(r"up (\S+)", "\n".join(con.command("uptime")))
ok(up0 and up1 and up1.group(1) >= up0.group(1), "the drive did not reboot (up %s -> %s)" % (up0 and up0.group(1), up1 and up1.group(1)))
con._command = lose_first
try:
    con.command("about")
    ok(False, "past the cap a no-answer raises")
except soak.ConsoleError:
    ok(len(events) == 1, "past the cap a no-answer raises, no re-enumeration")
con.close()
sys.exit(1 if fails else 0)
