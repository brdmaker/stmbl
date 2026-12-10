# hwtest/suite: hardware test suite

A pass/fail check of a whole drive in about 5 minutes: firmware, console,
config flash, capture scope, crash handling, and under LinuxCNC the
smart-serial link, console and power field, enable cycles and motion. The
same tests run on the real drive and on the simulated one, so a failure can
be tried on the sim first.

```sh
cd hwtest/suite
./run_hwtest.sh hw --dc-volt 200      # the real drive: /dev/ttyACM0 + hm2
./run_hwtest.sh sim                   # the simulated drive
./run_hwtest.sh hw --phase-only drive # only the drive phase (no motion)
./run_hwtest.sh hw --only swing,motion  # tests whose name contains these
./run_hwtest.sh sim --phase-only faults # deliberate faults while moving (below)
```

**On `hw` the motor moves** (X ±300 mm at up to 500 mm/s, the
`hwtest/burnin` machine) and the drive is crashed and reset on purpose.
The machine must be safe to move. LinuxCNC and halrun must not be running.
For a motor slower than 500 mm/s set `HWTEST_MAX_VEL` (the bench's SGMAH
and SEW CMP40M at 202 V: `HWTEST_MAX_VEL=300`); without it the motion
cases fail on a following error.

Setup once (as for `hwtest/burnin-sim`):
```sh
make -C servoterm-cli
make -C linuxcnc/sserialterm all && sudo make -C linuxcnc/sserialterm install
make -C host && make -C host/lcnc && sudo make -C host/lcnc install   # sim only
```
The drive needs firmware with the smart-serial console (con_cmd / con_fb,
v0.9.18-274 or later).

## Phases

**drive**: no LinuxCNC. The drive's USB console (sim: `stmbl_host --drive
… --pty`, booted from a copy of `hwtest/burnin-sim/sim.conf`).

| Test | Checks |
|---|---|
| identify | `about`: firmware (and HV board) version |
| HAL | `HAL_OK2`, rt functions running, rt max below 90% of 200 µs |
| readings | DC bus above `--min-dc` (and within 5% of `--dc-volt`), HV temperature 5–70 °C, fault state disabled or CMD error |
| console | unknown command → `not found`; a line split over two USB writes is reassembled; a 70-character line is dropped with an error and the next command works |
| config dumps | `--dumps` (5) dumps byte-identical; the first is the baseline for every later comparison |
| config load | `--load` of the baseline plus a comment line: flash verified, HAL still running; the original loaded back, byte-identical |
| flashsaveconf | 3 saves, HAL still `HAL_OK2` after each (rt is stopped around the erase) |
| capture (USB) | a forced capture, 2 × 2048 samples, CRCs ok, DC bus samples plausible |
| reset | a RAM-only pin is back at its default, uptime restarts (hw), HAL running, config unchanged |
| fault record (hw) | `fault` → the drive resets, `crash` shows a bus fault at 0x30000000 and a PC in `fault()` |
| bootloader (hw) | 5 × `tools/bootloader.py` → ROM DFU → a 4-byte read with `:leave` → the app is back, HAL running; ROM bounces retried and counted |
| hardboot (hw) | `hardboot` erases the app → the stmbl bootloader's CRC check gives DFU over USB (no BOOT0) → `make btburn` restores it; only when the drive runs the repo's current build |
| update over USB (hw) | `servoterm-cli --update obj_app/stmbl.bin`: staged, applied, the bootloader copies it, the app is back with the same config, `servoterm-cli` exits 0; only when the drive runs the repo's build |
| setsserial recovery (hw) | `hardboot`, then 15 s later hostmot2 at 115200 and `setsserial flash …sibl.0.0 stmbl/STMBL_SS.BIN`: every block written, no SSLBP error, the app starts with the same config; needs `make ssfw_install` of the repo's build |
| safe mode (hw) | 3 crashes in a row → safe mode (no rt functions, console working); `reset` → normal boot, config unchanged; the record is cleared |
| watchdog (hw) | `wdtest main`, then `wdtest irq` → the watchdog resets the drive; `crash` says Watchdog with the command, `errlog` has the hang and a watchdog boot; config unchanged |

**lcnc**: LinuxCNC headless with this script as its DISPLAY, on a copy of
`hwtest/burnin` (hm2 + `hw_console.hal`) or `hwtest/burnin-sim`
(`stmbl_sim` + `console.hal`). The USB console stays the reference; the
smart-serial console is the pty `<run>/drive-con`.

| Test | Checks |
|---|---|
| link | LinuxCNC up, `about` over smart-serial, `sserialterm.0.active`, no drive fault |
| console pin | a pin written over smart-serial reads back there and over USB |
| console dump | `--dump` over smart-serial identical to the USB baseline |
| console long line | a 70-character line dropped with the error, the next works |
| power | the hm2 `power` pin within 25 W of the drive's `pe0.p_in` (8-bit field, 20 W steps) |
| machine on | the drive enables, the motor moves less than `--max-swing` (0.1 mm) at the enable, homes, no fault |
| enable cycles | machine off/on × 5: the drive follows (state 0 / 1), no kick, no fault |
| motion | `hwtest.ngc` (rapids ±300 mm, feeds, reversals, small steps): following error ≤ `--max-ferror` (0.5 mm), at rest ≤ `--max-ferror-rest` (0.02 mm), 500 mm/s reached both ways, no LinuxCNC error, drive still enabled |
| motion + console | the same, with a smart-serial `--dump` and queries running; dump identical, answers right |
| capture (smart-serial) | armed on `vel1.vel` rising through 50 rad/s, a rapid: 2 × 2048 samples, the crossing at t = 0 |
| power under motion | the power pin's peak during the program; pin and drive agree at rest |
| rt load | `HAL_OK2` under LinuxCNC; rt / frt maxima recorded; FAIL above `--rt-fail` (97%) |
| end | machine off disables the drive; no reboot during the phase, no crash record, config unchanged |

**ebrake** (hw and sim, only with `--phase-only ebrake`; **the axis moves at
up to 300 mm/s and is stopped on purpose**): emergency braking
(`docs/emergency_stop.md`). For each speed in `EBRAKE_SPEEDS` (50,150,300
mm/s) and each cause in `EBRAKE_KINDS` (off, link, fb, f3): a G1 move from
X-250, the cause fired at speed past X-100, the stop captured by the
drive's scope (the motor feedback's own angle `fb_switch0.mot_fb_no_offset`,
on the sim `hv0.sim_pos`; q current, DC bus, `fault0.stop`).

```sh
./run_hwtest.sh hw --phase-only ebrake
EBRAKE_SPEEDS=50 EBRAKE_KINDS=off,fb ./run_hwtest.sh hw --phase-only ebrake
```

| Cause | Fired by | Checks |
|---|---|---|
| off | LinuxCNC machine off | stop mode 1 (quick stop) |
| link | `<board>.sserial.port-0.run = 0` for 2 s | stop mode 1 |
| fb | `fault0.mot_fb_error = 1`, relinked to what it was linked to after (`enc_fb0.error`, `yaskawa_abs0.error`, ...) | stop mode 2 (dynamic brake) |
| f3 | `hv0.drop_link = 1.5` (the F4 sends the F3 nothing; the F3 brakes on its own) | stopped |

Every case: at speed at the trigger (70 % or more), standing still within
the capture, peak current at most 1.3 × `--ebrake-max-cur` (10 A), the bus
below `--ebrake-max-dc` (380 V); then machine on, homed, a move, no crash
record. Distances and times go to the summary.

**faults** (hw and sim, only with `--phase-only faults`; **the axis moves
and is faulted on purpose**): a fault while moving, end to end. Each case:
a G1 move from X-250 towards X250 (`--fault-speed`, default sim 300 mm/s,
hw 100 mm/s = 600 rpm on the 10 mm/rev burn-in axis), the cause injected at
cruise past X-100 (through a console opened ahead: servoterm-cli takes 1-2 s
to start on the Pi), the drive's scope capturing the stop (angle,
`hv0.iq_fb`, `hv0.dc_volt`, `fault0.stop`, `fault0.state`). Checked in
every case:

- the fault code: `fault0.last_fault` (names from `shared/common.h`);
- the stop: at speed at the trigger, standing still within the capture
  (~0.7 s), never faster than at the trigger (no runaway), the stop mode the
  config asks for (`fault0.cmd_stop`, `fb_stop`, `err_stop`, `en_stop`; an
  HV fault: 0), peak current ≤ 1.3 × `conf0.max_ac_cur`, the bus below
  `conf0.max_dc_volt`;
- LinuxCNC off within 3 s, with the message the cause gives;
- the cause still there: LinuxCNC asks for machine on and the drive must not
  enable (a scope armed on `fault0.en_pid` must not trigger) and must report
  the fault again; for a cause that only acts in motion, the next move must
  trip again;
- the cause cleared: machine on, homed, moves both ways, no fault (hw: no
  crash record).

```sh
./run_hwtest.sh sim --phase-only faults                    # all 8, about 4 min
./run_hwtest.sh sim --phase-only faults --only estop,mot_fb
# the hw cases as hw runs them (hw injections, hw speed), on the sim:
FAULTS_INJECT=hw ./run_hwtest.sh sim --phase-only faults --fault-speed 100 \
    --only mot_fb,hv_timeout,ferror,encmon,cmd_link,estop
./run_hwtest.sh hw --phase-only faults --only mot_fb,hv_timeout,ferror,encmon,cmd_link,estop
```

| Case | Injected | Expected | Runs on |
|---|---|---|---|
| `mot_fb` | sim: `enc_fb0.sim_fail = 1` (a broken cable: position frozen); hw: `fault0.mot_fb_error = 1`, its link put back after | MOT_FB_ERROR, stop `fb_stop` (2: dynamic brake), no enable while it persists | sim, hw |
| `hv_timeout` | `hv0.drop_link = 1.5` (the F4 sends the F3 nothing); 4 s more at rest for the persist check | HV_TIMEOUT_ERROR, fault0 stop 0 (the F3 brakes on its own: `brake_on_loss`), no enable during a drop | sim, hw |
| `ferror` | `fault0.max_pos_error = 0.3` rad (below LinuxCNC's FERROR); sim: the axis runs into hard stops near X0 (`hv0.sim_min_pos` / `sim_max_pos`); hw: `pid0.max_torque = 0` at cruise (an overloaded axis) | POS_ERROR, stop `err_stop` (2), the next move trips again | sim, hw |
| `encmon` | `fb_switch0.mot_offset` + 40° electrical (a wrong commutation offset; under 90°: no runaway) | FB_MON_ERROR (encoder monitor), stop `fb_stop`, the next move trips again; skipped without `encmon0` (the sim run links it) | sim, hw |
| `cmd_link` | `<board>.sserial.port-0.run = 0` (hm2's pin; the sim has `stmbl-sim.0.sserial.port-0.run`) | CMD_ERROR, quick stop (`cmd_stop` 1); LinuxCNC: following error. Link down: machine on doesn't enable the drive; link back with LinuxCNC on: the drive stays off and reports the fault (no restart by itself) | sim, hw |
| `estop` | LinuxCNC E-stop | no fault, quick stop (`en_stop` 1); machine on refused in E-stop, the drive never enabled (needs `motion.enable` from the E-stop: DEBUGNOTES 2026-12-02) | sim, hw |
| `bus_ov` | no brake chopper (`hv0.sim_chop_r = 0`), 20 × the motor's inertia (model and `conf0.j_sys`), machine off at 500 mm/s | no fault: the bus clamps just under `max_dc_volt` (current scaled down from `high_dc_volt`), the F3's 410 V not reached; the axis is hardly braked (coasts ~340 mm) | sim |
| `mains_loss` | `hv0.sim_mains = 0` at cruise | the move ends normally on the caps' energy; HV_VOLT_ERROR once the bus is below `fault0.min_dc_volt` (20 V); no enable without mains | sim |

On hw the cases need the burn-in machine (`hwtest/burnin`) and a motor that
is safe to move uncoupled; the speeds stay at `--fault-speed` (the retrip
moves at 50 / 100 mm/s). The sim run links the encoder monitor (`link
encmon`, with the simulated motor's model) in its copy of the config.

**post** (hw): after LinuxCNC has exited, a USB `--dump` must take no
longer than 1.5 × the one before LinuxCNC. The smart-serial link has timed
out by then; a console still treating it as active slowed all output.

On a following error or a failed machine-on, the drive's commutation,
feedback and controller pins go to `diag.txt`.

**Use one console at a time.** The drive sends all its output to both
consoles, so USB traffic while a smart-serial command runs ends up in its
answer (and the other way round). The tests keep to that.

## Results

`runs/<target>-<date>-<time>/` (git-ignored):

| File | Content |
|---|---|
| `summary.md` | PASS / FAIL, every test with time and detail, measurements (rt, following error, dump times, power, enable swing, …) |
| `results.tap` | TAP |
| `results-drive.json`, `results-lcnc.json`, `results-post.json` (`-ebrake`, `-faults`) | per phase, machine-readable |
| `hwtest.log` | every console command and answer, with time |
| `diag.txt` | drive state at a failure |
| `*.conf`, `*.csv` | dumps and captures (`fault-<case>.csv`; `enable-watch-*.csv` when the drive enabled where it must not) |

For hours of motion use `hwtest/soak`; for a board-level test of a
feedback port (no motor) `hwtest/fbtest`.
