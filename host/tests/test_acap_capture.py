"""The accelerometer capture (shared/comps/acap.c) downloaded as servoterm-cli
--capture --capture-comp acap does it, from a simulated drive on a pty
(stmbl_host --pty) with vibsim feeding acap: 8192 samples of x y z in g, the
trigger at t = 0, gravity on z.

The dump is 83 kB, more than the simulated console's 64 kB FIFO: the drive
waits for the host to read, as the firmware's _write does (src/syscalls.c);
before, the simulation dropped the rest and the download failed (DEBUGNOTES
2026-12-16, "acapdump through the simulated drive's pty").
python3 host/tests/test_acap_capture.py"""
import os
import shutil
import subprocess
import tempfile
import time
import unittest

HOST = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(HOST)
CLI = os.path.join(ROOT, "servoterm-cli", "servoterm-cli")
CONF = "#stmbl_name head\nlink pid\n"


class AcapCapture(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.conf = os.path.join(self.dir, "drive.conf")
        with open(self.conf, "w") as f:
            f.write(CONF)
        self.tty = os.path.join(self.dir, "tty")
        self.drive = subprocess.Popen([os.path.join(HOST, "stmbl_host"), "--drive", self.conf, "--pty", self.tty],
                                      cwd=HOST, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        end = time.time() + 10
        while not os.path.exists(self.tty) and time.time() < end:
            time.sleep(0.05)
        time.sleep(0.3)

    def tearDown(self):
        self.drive.terminate()
        self.drive.wait()
        shutil.rmtree(self.dir)

    def test_capture_csv(self):
        csv = os.path.join(self.dir, "acap.csv")
        setup = ["load vibsim", "load acap", "vibsim0.rt_prio = 1", "acap0.rt_prio = 2", "stop", "start",
                 "vibsim0.noise = 0.05", "acap0.div = 4", "acap0.pre = 0.25", "acap0.trig_g = 0.15"]
        args = [CLI, "-d", self.tty, "-t", "1"]
        for c in setup:
            args += ["-c", c]
        args += ["--capture", csv, "--capture-comp", "acap", "--capture-timeout", "60"]
        p = subprocess.run(args, capture_output=True, text=True, timeout=120)
        out = p.stdout + p.stderr
        self.assertEqual(p.returncode, 0, out[-500:])
        self.assertIn("capture 3 x 8192 samples", out)
        rows = [l.split(",") for l in open(csv).read().split()]
        self.assertEqual(rows[0], ["t", "acap0.x_g", "acap0.y_g", "acap0.z_g"])
        data = [[float(x) for x in r] for r in rows[1:]]
        self.assertEqual(len(data), 8192)
        t = [d[0] for d in data]
        self.assertEqual(sum(1 for v in t if v < 0), 2048)          # a quarter before the trigger
        self.assertAlmostEqual(t[1] - t[0], 4 / 26667, delta=1e-7)    # div 4
        zmean = sum(d[3] for d in data) / len(data)
        self.assertAlmostEqual(zmean, 1.0, delta=0.05)                # gravity: the capture keeps it

    def test_bad_comp(self):
        p = subprocess.run([CLI, "-d", self.tty, "--capture", "x.csv", "--capture-comp", "vib"],
                           capture_output=True, text=True, timeout=30)
        self.assertEqual(p.returncode, 2)
        self.assertIn("--capture-comp: scope or acap", p.stderr)


if __name__ == "__main__":
    unittest.main()
