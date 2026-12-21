#!/usr/bin/env python3
"""soak.py's non-finite reading check (brdmot #7) without a drive: a fake
console answers pid0.vel_error = -inf once, then normal values. The soak must
record one `nonfinite` event (info) with the re-reads, count it, and go on."""
import os, sys, tempfile, argparse
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import soak

class FakeCon:
    def __init__(self):
        self.vel = ["-inf", "0.0123", "0.0121", "0.0124", "0.0122"]
    def command(self, cmd, quiet=0.25, total=5.0):
        if cmd == "hal":
            return ["HAL state:  HAL_OK2", "rt time: 115.0(max 143.0)us/200.000000us"]
        if cmd == "uptime":
            return ["up 01:00:00"]
        if cmd == "pid0.vel_error":
            return ["pid0.vel_error = %s" % self.vel.pop(0)]
        vals = {"fault0.state": "2.0", "fault0.fault": "0.0", "hv0.dc_volt": "200.4", "hv0.hv_temp": "40.0",
                "iit0.temp": "30.0", "pid0.pos_error": "0.0001"}
        return ["%s = %s" % (cmd, vals[cmd])] if cmd in vals else ["not found"]

def main():
    out = tempfile.mkdtemp(prefix="soak-nonfinite-")
    p = argparse.ArgumentParser()
    args = soak_args(out)
    run = soak.Run(args)
    ok = soak.health_check(run, FakeCon(), 1)
    ev = [e for e in run.events if e[1] == "nonfinite"]
    good = len(ev) == 1 and "-inf" in ev[0][3] and "0.0123" in ev[0][3] and not ev[0][2] and run.nonfinite == 1
    print("%s - one nonfinite event with its re-reads: %s" % ("ok" if good else "not ok", ev))
    s = run.summary(final=True) if hasattr(run, "summary") else None
    txt = open(os.path.join(out, "summary.md")).read()
    good2 = "| Non-finite readings | 1 |" in txt
    print("%s - counted in the summary" % ("ok" if good2 else "not ok"))
    return 0 if good and good2 else 1

def soak_args(out):
    # soak.py's own defaults, as main() parses them
    import shlex
    old = sys.argv
    sys.argv = ["soak.py", "--out", out, "--target", "test"]
    try:
        parser = None
        captured = {}
        orig = argparse.ArgumentParser.parse_args
        def grab(self, *a, **k):
            r = orig(self, *a, **k); captured["a"] = r; raise SystemExit(0)
        argparse.ArgumentParser.parse_args = grab
        try:
            soak.main()
        except SystemExit:
            pass
        finally:
            argparse.ArgumentParser.parse_args = orig
        return captured["a"]
    finally:
        sys.argv = old

if __name__ == "__main__":
    sys.exit(main())
