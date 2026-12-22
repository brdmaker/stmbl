# Debug notes

Running log of debug findings, gotchas, and open issues. See `CLAUDE.md` for
the rule on keeping this updated.

Entry format:

```
## YYYY-MM-DD  short title
- Area:     where it lives (file / subsystem)
- Status:   Open | Fixed | Workaround | Known | Note
- Symptom:  what was observed
- Cause:    root cause (if known)
- Fix:      what was done, or the idea for a fix
```

---

## 2026-12-22  Code review of the drive: findings filed as brdmot issues #9, #21-#34
- Area:     shared/comps, src/comps, stm32f303, linuxcnc/stmblcan
- Status:   Open
- Symptom:  15 issues, each with how it was checked (simulator, the drive's code run on the PC, or read). The ones
            that matter for safety: a NaN command reaches the HV board (#9); a silent smartabs / dmm encoder reads
            as good (#21); encf takes a long low pulse as a frame (#22); a stray byte blocks sserial reply_mode 1
            with the drive enabled (#24); the F3's current-offset fault is cleared at once (#25); stmblcan's pins
            look healthy on a dead bus (#27); can keeps an old enable (#28); aborted align phasing (#29); ramp's
            en = 0 (#30).
- Cause:    in each issue. None tried on hardware.
- Fix:      none yet; each with its own test and entry here. Clean: ASan/UBSan over tests/*.test, ebrake, bus, vib
            and abs; and about 36 failure scenarios on the burn-in axis (jams, brown-outs, link flaps, encoder
            dropouts, enable chatter), not yet in the suite.

## 2026-12-17  hm2 probe: one lost reply failed the LinuxCNC start (brdmot issue #1)
- Area:     brdmaker/linuxcnc 2.9.10 `src/hal/drivers/mesa-hostmot2/sserial.c`
  (hm2_sserial_get_bytes, the discovery in hm2_sserial_parse_md)
- Status:   Fixed (2.9.10 06f5fd0cb1, revised after review; master branch hm2-sserial-probe-retry 3d44272dc1; upstream draft brdmot docs/upstream/linuxcnc-hm2/10, not submitted)
- Symptom:  a load with one dropped request (sserial0.test_drop) found the
  drive 4 of 10: "Timeout trying to read config data", or silently no remote.
- Cause:    (1) a lost config-read reply leaves the channel's CS status at
  0x20 "Communication error"; every later read waited for it to clear and
  timed out. Re-running the read keeps it; stop (0x800) plus a setup start of
  the channel clears it. (2) A lost discovery reply looks exactly like an
  empty channel (cs 0001e188, user registers 0). A second discovery straight
  away was lost too (4 of 40): the drive holds the broken packet until its
  link times out (sserial0.timeout 100 frt ticks = 5 ms).
- Fix:      hm2_sserial_discover(): setup start as stopstart does, rerun while a
  configured channel is empty (once) or a remote seen before is missing (<= 4
  runs, 25 ms timed with rtapi_get_time before each restart); a failed read
  restarts the port through it and tries again (up to 4). The first version
  (aadd836a9c) had review-found faults: instance[myinst] (instances are
  packed), restart with mode 0 of one channel only, a fallback to the first
  run's registers (blank name, "No GTOC", 1 of 40), and rtapi_delay capped at
  10 us (the "25 ms" was ~5). Master + fix: 100 of 100 with 1-3 drops, clean
  10/10, ports run after it; clean loads +0.16 s with unused channels. Test: hwtest/timing/sserial_startfail.sh part 3 (the
  load with the drop must find the drive): 3 of 10 old module, 10 of 10 new.

## 2026-12-03  hm2's stbl `scale` parameter never reached the drive (two bugs, LinuxCNC and here)
- Area:     LinuxCNC hm2 sserial.c (brdmaker/linuxcnc 2.9.10); src/comps/sserial.c (LBP remote write)
- Status:   Fixed
- Symptom:  `setp hm2_7c81.0.stbl.0.0.scale 0.1` plus a port restart left the
  drive's sserial0.scale unchanged, silently. With the hm2 fix: the value
  arrived, but hm2 reported `Error after doit clear` / `Problem found writing
  sserial parameter scale` (CS 0x00402008: local errors 3 Timeout, 13), so a
  write back to the old value was skipped.
- Cause:    (1) hm2: the instance array is hal_malloc'd for num_sserials (1 with
  `sserial_port_0=` only) but the probe loop runs over md->instances (2 on the
  7C81). Instance 1's fields are written over the next block, the remote's
  params[]: params[0].type 0x10 -> 0, so update_params skips it.
  hm2_sserial_wait() tested `(1 < remotes[r_index].index)`, with r_index ==
  num_remotes (past the array) on every start/stop. Its errors were
  overwritten by the next state3. (2) stmbl: remote writes (CT_RW, wr=1) were
  stored but never answered; local writes answer one 0x00 byte without CRC.
- Fix:      hm2: allocate the instance array for md->instances (first done
  by limiting the loop to num_instances: that brought back LinuxCNC #1747,
  port 1's pins stayed smart-serial, 18 sserial.01.* params; the loop is
  where an unused port's pins go back to GPIO); wait() takes a channel mask; the
  error path breaks to case 100; the float compare uses 64 bits; the 32-bit
  LBP_FLOAT is read into a float; the num_confs bound; cleanup() started at
  instance 1, now 0 (fork 2.9.10 da17ad5ccf, c22682b8d4; report in
  brdmot docs/upstream/linuxcnc-hm2/, one issue per bug, each checked
  on master 412091e3c2 with a fix branch hm2-sserial-* / hm2-spix-unregister). stmbl: the remote
  write sends the same one-byte ack. Test: hwtest/suite lcnc
  `smart-serial parameter: hm2's stbl scale reaches the drive, and back`
  (fails with the package hostmot2.so: 0.25 not at the drive). The firmware
  half was shown by hand before the fix (0.1 arrived, the write back to 0 was
  skipped). No host test: the LBP parser is the DMA component on the F4.
  Bench 12-03 with both fixes (HWTEST_MAX_VEL=300, this SGMAH's speed; at
  500 the motion cases stop on a following error with either hm2): lcnc
  16/17 (rt load 196.9 us of 200, the open rt budget), faults 6/6. In a run
  where the machine had just faulted, this test's port restart under
  LinuxCNC took the drive to RT_TOO_LONG (the missed ack then showed as
  `Error after doit clear`): the same open rt budget as cmd_link's restart.

## 2026-12-09  Soak: the watchdog reset the drive after 20 min (the decode interrupt starved the main loop)
- Area:     src/comps/yaskawa_abs.c (the decode interrupt below rt)
- Status:   Fixed (4 h soak hw-20261209-104827 PASS)
- Symptom:  4 h soak under LinuxCNC at 300 mm/s, cycle 30 (20 min): hm2 "Smart
  Serial Comms Error ... Port 0 will be stopped", joint 0 following error,
  machine off; the USB console gone at the same moment. The drive's crash
  record: watchdog (hang), rt in reslimit0, no nrt function, uptime 1210 s.
- Cause:    the decode interrupt (priority 4, below rt, above the main loop) took
  whatever time rt left. Under load it started too late to finish, rt
  preempted it and decoded inline (longer), the next one started later still
  and was thrown away too: once in that loop the interrupt burned all of rt's
  idle time and the main loop, which feeds the watchdog, got none for 2 s.
  Not caught in the act (the counters didn't exist yet). In the next soak
  the interrupt missed its window only at start-up (dec_skip 214, late_seq
  362 in the first minute); in the 4 h after that dec_skip rose by 1 and
  late_seq not at all.
- Fix:      the interrupt only starts what it can finish: rt records its start
  (rt_t0) and a deadline (the period less 65 us); past it the interrupt gives
  up at once (dec_skip) and rt decodes inline, as before the interrupt. No
  host test: interrupt timing on the F4; the test is the hwtest soak
  (`run_soak.sh hw --hours 4`, SOAK_MAX_VEL=300): FAIL at 20 min before,
  PASS 4 h after (366 cycles, 0 fault recoveries, rt max 182 us).

## 2026-12-08  Flash: 1.6 KB left of the application area; the pin name table was 51 KB
- Area:     shared/hal.h (pin_t), shared/hal.c, src/hal_tbl.c (tools/create_hal_tbl.py)
- Status:   Fixed
- Symptom:  the F4 image was 457 148 of the 458 752 bytes its area (448K, sectors
  4-7) holds; the next feature wouldn't have fit.
- Cause:    the HAL's pin names were a table of 24-byte slots (PIN_NAME): 2132
  pins, 51 168 bytes, for 14 682 bytes of names, 1136 of them distinct. The
  rest of the image: the code (~280 KB) and the HV board's firmware (112 KB,
  for hv_update).
- Fix:      pin_t is a pointer to its name; the compiler keeps each distinct
  name once (one translation unit). pin_by_name / pin_by_pin_inst return
  the name. The image is 420 040 bytes: 38.7 KB free. The HV board's image
  (the same hal.c) is 3.5 KB smaller too; its firmware version is unchanged,
  so a running HV board needn't be updated. Bench: the config dump and all
  2418 lines of `show` (names, links) the same as before; host check passes;
  hwtest lcnc and faults (see the commit). No new test: the HAL's name
  lookups run in every host test and console case.
  Next candidates if space runs short again (measured): the 58 config
  templates (conf_templates.o, 37.8 KB of text), newlib's printf, scanf,
  strtod, dtoa and pow (38.4 KB together; only partly avoidable).

## 2026-12-08  sserial: garbage in the receive buffer kept the link "alive": no remote until a power cycle
- Area:     src/comps/sserial.c (parse, frt), the receive path
- Status:   Fixed (the timeout); Note (the receive-path guard, not seen needed)
- Symptom:  after a dropped request hit hm2's probe (sserial0.test_drop): every
  probe after found no remote, for minutes; sserial0.available stuck at 89,
  connected 1 with nothing on the Pi running, irq_count still.
- Cause:    every parser branch reset the link timeout when it recognised a
  command byte, before its packet was complete. Garbage that looked like a
  long command waited for bytes; in mode 1 the frt pends the parse every
  period while bytes wait ("missed idle interrupt"), so the timeout was
  reset every 50 us and the buffer never dropped. Also: available stayed
  89 through three probes, so nothing came in at all then; the USART's
  overrun flag (it holds off the DMA until SR then DR are read, and only the
  idle interrupt read them) or the DMA stream stopped would explain that,
  not proven (no register read on the console).
- Fix:      the timeout is reset by a reply sent or new bytes only; a partial
  packet times out after 5 ms and is dropped. And rx_check every frt:
  the DMA stream off or ORE set restarts the receive DMA (pins rx_state:
  what was seen, rx_heals: restarts; 0 in all runs since). Bench: 5 of 5
  probes with a dropped request, the drive clean after each (before: stuck
  after one). Test: hwtest/timing/sserial_startfail.sh (its probe part). No
  host test: the parser is the DMA component.

## 2026-12-08  make update: "fwend: no reply" once, at 100 %
- Area:     servoterm-cli --update / the drive's fwend
- Status:   Note (not reproduced: 12 flashes in a row 2026-12-21, 6 make update
  and 6 make ssburn, all fine; ~18 updates since; brdmot #3 closed)
- Symptom:  the image staged (457 148 bytes, 100 %), then "fwend: no reply"; not
  applied, the drive came back on its old firmware (a watchdog reset, below). The drive's smart-serial receive was stuck at
  the time (entry above). The next make update went through.
- Cause:    the drive hung in fwend: errlog "HANG: watchdog reset cmd fwend nrt
  term0" (boot 74, uptime 838.9 s), the watchdog reset it, nothing applied.
  Likely starved: in that stuck receive state the frt pended the sserial
  parse interrupt (priority 2, above nrt) every 50 us, and fwend's CRC over
  the image runs in nrt. Not proven; fwend has passed every other time.
  The crash record it left made the next hwtest faults run fail every case
  ("crash record: ... the watchdog reset it") until `crash clear`.
- Fix:      the stuck state is fixed (entry above). If it comes back: fwend
  feeding the watchdog through its CRC, as long console output does.

## 2026-12-07  hwtest faults hv_timeout once reported HV_VERSION_ERROR instead of HV_TIMEOUT_ERROR
- Area:     shared/fwver.h (the F3's version from its state rotation), src/comps/hv.c
- Status:   Fixed
- Symptom:  faults phase, hv_timeout (hv0.drop_link = 1.5 while moving): last_fault
  19 HV_VERSION_ERROR; the stop itself was right (19 ms, LinuxCNC off after
  0.06 s). 1 of 8 runs; at rest, 1 in 5 drops.
- Cause:    hv0 re-inits the F3's version on every link timeout (running -1)
  and learns it from the rotation again. hv_fwver_word took the first
  wrap of the rotation as "a whole rotation without the version word" and
  set 0 (an F3 from before versioning). After an init the words come in
  from mid-rotation, so that wrap wasn't a whole rotation: fw_version read
  0 for ~2.4 ms (scope: -1, 0, then 3), and with no other fault at that
  moment hv0 raised HV_VERSION_ERROR.
- Fix:      0 only from the second wrap after an init (fwver.h `wraps`).
  Test: host/tests/test_hv_link.c "fwver" (3 cases; the first fails with
  the old rule). Bench: 40 drops at rest with the scope armed on
  hv0.fault 19: none (before: the 5th).

## 2026-12-07  rt 196-198 us of 200 under LinuxCNC: the Yaskawa decode moved out of rt
- Area:     src/comps/yaskawa_abs.c (decode interrupt), Makefile (rt objects -O2), src/comps/hv.c
- Status:   Fixed
- Symptom:  rt 160 us average, 196-198 us at most under LinuxCNC motion (the
  hwtest "rt load" case failed in every run; a smart-serial restart, or
  sserial0.reply_mode 0 at runtime, gave RT_TOO_LONG: 208.6 us).
- Cause:    yaskawa_abs0 was 46 us of it, 39 us the decode of the last reply
  (the encoder off: rt 154 -> 108 us). The rest at -O1 (the firmware's
  default) cost less than thought: -O2 for this config's rt objects gave
  ~7 us (adc0 31.7 -> 27).
- Fix:      the decode runs in a software interrupt below rt (HASH_RNG's
  vector, priority 4) in rt's idle time: pended by the turnaround, it waits
  for the reply's end (2 us without an edge after 16), decodes, publishes
  with the request's number; rt takes it, else decodes inline (dec_late;
  pin dec_irq = 0 for the old way). The same latency (the next rt took the
  reply before too). Two findings on the way: (1) waiting by polling
  DMA1 NDTR and TIM4 CNT back to back delayed the capture DMA: 9-15 frame
  errors in 311 000 polls against 0, so the wait is timed by SysTick and
  looks at NDTR once a microsecond (0 against 0 then); (2) the line makes
  one last edge > 2 us after the closing flag (6 % of polls): a good frame
  with up to 4 trailing edges stands, anything else is decoded again in
  rt. Also -O2 -fno-math-errno for the rt objects (+360 bytes), which
  showed the HV image's start declared as one byte and read past
  (-Warray-bounds): now an array. Bench: rt 114 us average, 156 us at
  most under LinuxCNC motion; hwtest lcnc 17/17 (the rt load case passes
  for the first time), faults 6/6; 14 frame errors in 3.4 million polls.
  With tx_delay 48 (the entry above) the reply ends ~6 us later, and under
  LinuxCNC with the drive enabled the interrupt sometimes hasn't finished
  when the next rt starts: 1535 inline decodes in 2.09 million polls
  (0.07 %, late_seq), rt max 181 us; lcnc 17/17, faults 6/6 again. Less
  headroom than at 42, for the encoder's sake; decoding while the reply
  comes in would win the rest back.
  Test: hwtest/suite lcnc "rt load under LinuxCNC" (hardware: interrupt
  timing, nothing the host simulator runs).
  Flash: the image was 456 608 of the 458 752 bytes the 448K area holds;
  2026-12-08 the pin table freed 37 KB (entry "Flash: 1.6 KB left").

## 2026-12-07  yaskawa_abs0.tx_delay 42 -> 48: the good window moved with the decode out of rt
- Area:     conf/template/yaskawa_abs_fb0.txt, src/comps/yaskawa_abs.c
- Status:   Fixed (the value); Open (why whole ranges fail)
- Symptom:  after the decode moved out of rt: 13-54 "no reply" polls (0 edges)
  per 40 smart-serial stop/start cycles at tx_delay 42, against 0-1 with
  the decode in rt; at steady state 0 either way.
- Cause:    where the request sits in the rt cycle matters, in either mode:
  per 40 stop/start cycles (stopped / running, noreply): 0 us 0/0 (brdmot tools/bench/yab_linkcycle.sh; but 298
  frame errors stopped), 20 us 11165/30192, 25 27258/9289, 30
  110569/116465, 35 563/1328, 40 0/16, 45 0/0, 50 0/0, 55 0/2, 60
  464/4707; decode in rt: 20 us 115/216, 60 24148/23217. The turnaround
  always happened (no_turn 0): the encoder didn't answer, or nothing came
  in. What in rt spoils those windows is not found; 42 sat near an edge
  once rt got shorter.
- Fix:      48 us. LinuxCNC soak, 2 cycles each (brdmot tools/bench/
  yab_delaysweep.sh): 40 us 261 bad of 393 000, 45 6, 48 0, 50 0; 40
  stop/start cycles at 48: 1 frame error. Pins no_turn, late_seq, late_n
  and late_dn count the decode's fallbacks and their reasons.
- Update 2026-12-14: reproduced with the drive alone (no hm2 traffic):
  tx_delay 30 loses 35-60 % of polls (noreply, 0 frame_er), 48 none. Sweep:
  18-34 us bad (20-45 %), 12-16 and 36-48 good. Ruled out: io0 (moved to the
  end of rt the window stays, 26-34 us, plus 50-60 us; an earlier "io0 first:
  30 us clean" didn't hold), and ADC3's conversion (a test build without it,
  and with PC2's 144-cycle sample cut to 3: unchanged). The window doesn't
  follow a component and fails only some polls: something asynchronous, or
  a phase against the frt / another timer. Needs a scope or logic analyser
  on the Z pair and TXEN (125 ns chips); the bench has none.

## 2026-12-07  sserial: index_out taken from a process-data frame with a bad CRC
- Area:     src/comps/sserial.c (process-data RPC)
- Status:   Fixed
- Symptom:  found reading the code, not seen on the bench.
- Cause:    PIN(index_out) (to idx_home0.index_en) was set from the frame's
  bytes before the CRC check; every other output pin waits for crc_ok. A
  corrupted frame could arm an index homing.
- Fix:      only from a frame with a good CRC. No automated test: the parser
  is the F4's DMA component (no host build), and a hardware test would
  need a card that sends a bad CRC with the index bit set.

## 2026-12-07  hm2 at load sometimes finds no remote on the drive's port (LinuxCNC then fails to start)
- Area:     src/comps/sserial.c frt_func (the link timeout, reply_mode 1), shared/sserial_sync.h
- Status:   Fixed
- Symptom:  now and then hm2 loads without the stbl remote: no `Board
  hm2_7c81.0.stbl.0.0 ...` line, no error; LinuxCNC stops at the first net
  to it (`./stmbl.hal:15: Pin 'hm2_7c81.0.stbl.0.0.pos_cmd' does not exist`,
  the hwtest lcnc phase "produced no results"). The next load works. Seen
  4 times in 94 loads on 2026-12-07 (hm2_spix without the unregister fix
  1/41, with it 3/53 incl. one LinuxCNC start: the same thing), mostly right after USB
  console traffic (servoterm-cli, drvget.py), HAL_OK2 on the drive.
- Cause:    the drive didn't answer a request of the probe (user2, the
  parameter discovery word, read 0, so hm2 took the channel as empty). On a
  timed-out link (idle > 5 ms: every probe) the frt drops the receive buffer
  (rxpos = bufferpos), and it read the DMA position twice: once for the
  alive check, again for the drop. Bytes that came in between (a few
  hundred ns of every 50 us frt period) were dropped unseen: a new
  request's first bytes. The rest parsed misaligned, no reply.
  reply_mode 0 can't be compared on this config: it overran rt (below).
- Fix:      mode 1 drops only up to what the alive check saw
  (sserial_timeout_rxpos, shared/sserial_sync.h); mode 0 as before.
  Bench: 0 of 200 probes missed (before 3 of 50, the same conditions:
  `hal` over USB before each). Tests: host test_adc_sum (the rule; fails
  with the old one), hwtest/timing/sserial_discovery.sh with CONSOLE=1 and
  N=200 (hardware; one load is ~4 s).

## 2026-12-03  sserial: pos_fb reads 0.000 for a whole run after a slow port start
- Area:     LinuxCNC hm2 (state 2 after a failed start), src/comps/sserial.c (the parser's link timeout)
- Status:   Fixed (2026-12-08)
- Symptom:  halrun on LinuxCNC master (and with the hm2 fixes), drive disabled at
  -1.846 rad: after some port restarts whose start took 7-18 servo cycles in
  state 2 (normally 2), hm2's pos_fb read 0.000 for that whole running period
  (~2 s), vel_fb 0, fault-count 0; the next restart was normal again. 3 of
  ~30 restarts before 2026-12-07, none in 210 after.
- Cause:    a failed start. Reproduced with sserial0.test_drop (drops the first
  bytes of the next request on an idle link, as the race fixed 2026-12-07
  did): state 2 18 cycles, hm2 "Error after doit clear (channels 0x1, data
  0x1)" (the card: the channel didn't start), then 2490 of 2492 cycles
  pos_fb 0.000, fault-count 0. hm2 only reported the failed start and went
  on to state 3: DoIts on a channel that wasn't running, no error bit. Not
  the encoder: an encoder outage (tx_delay 30) gives fault 2 and the held
  position, not 0. On the drive the dropped bytes left garbage that held
  the link "alive" for good (2026-12-08 entry below); whether that or hm2
  alone made the zeros is open: with today's drive a failed start without
  hm2's retry didn't (1 case).
- Fix:      hm2 (brdmaker/linuxcnc 2.9.10): a failed start stops and starts
  the port again, 3 times, then state 10 ("a remote didn't start after 3
  tries"). The drive: the timeout fix below. Test:
  hwtest/timing/sserial_startfail.sh (20 restarts with a dropped request: no
  zero run; then 5 probes with a dropped request: the clean probe after each
  finds the drive). Bench: 0 bad runs, starts retried 2-3 times per 20-30
  restarts, each at the first retry.
## 2026-12-03  sserial: LBP RW requests read past slave[] and stored writes unchecked
- Area:     src/comps/sserial.c (CT_RW read / write); shared/lbp_mem.h
- Status:   Fixed
- Symptom:  found reading the code next to the write-ack fix, not seen on the bench.
- Cause:    a read copied 1 << ds bytes from slave[address] for any 16-bit address
  (the bound check was commented out, "causes timeouts": it then sent no
  reply); slave[] is ~440 bytes at the end of the port's ctx, so a corrupted
  address could read up to 64 KB past it (a bus fault past SRAM). Neither
  reads nor writes had their CRC checked (only process data did), so a
  corrupted write was stored, and since the ack fix also acknowledged.
  A write ending on the last byte was refused (`<` for `<=`). The bootloader's
  shared/lbp_dev.c already did all of it right.
- Fix:      as lbp_dev.c: RW requests with a bad CRC get no reply and count
  in sserial0.crc_error; reads past the table answer zeros; both through
  shared/lbp_mem.h (also used by lbp_dev.c). Test: host/tests/test_lbp_mem.c
  (make -C host check); the old `<` fails its last-byte cases. Bench: hm2
  discovery, 20/20 scale writes, crc_error 0.

## 2026-12-02  faults phase on the bench: 3 of 6 fail where the simulator passes
- Area:    `src/comps/hv.c` (rx), hm2 smart-serial restart / `linrev`, `hwtest/burnin/stmbl.hal` (E-stop chain); `hwtest/suite` faults
- Status:  Fixed (all three; the faults phase 6/6 in every run since 2026-12-03)
- Symptom: `run_hwtest.sh hw --phase-only faults` on drive 206E35A05631 (SGMAH): mot_fb, ferror, encmon pass (stops in 18-19 ms, 0.1-0.2 mm at 600 rpm); hv_timeout, cmd_link, estop fail. All 8 pass on the sim. Run: hwtest/suite/runs/hw-20261202-145144.
- Cause:   Each where the sim substitutes its own model:
  (1) hv_timeout: hv0 re-arms its RX DMA only when it sends; during drop_link
  the buffer keeps the last valid reply, which passes the CRC every tick and
  resets ctx->timeout: no HV_TIMEOUT, and the F4 reads the F3's old fault and
  values as fresh. The sim's hv0 (host/hw/hv.c) is a model, not this code.
  (2) cmd_link: the drive behaves as on the sim (CMD_ERROR, disabled, last_fault
  1); on the bench, when the Mesa port restarts, LinuxCNC's position jumped
  past +1000 mm (soft limit), so LinuxCNC tripped on ferror, not the amp
  fault. Not yet known: hm2 re-basing the position, or linrev's turn count
  cleared (index_clear) on the restart. stmbl_sim doesn't model the restart.
  (3) estop: the bench chain goes through estop_latch (watchdog fault-in), the
  sim's has none; right after the software E-stop LinuxCNC wasn't in
  STATE_ESTOP (the chain, or the check reads too early). Machine off 0.16 s.
- Fix:     (1) Fixed 2026-12-03: hv0 parses each reply once
  (hv_rx_armed() when a request goes out, hv_rx_take() on a whole packet;
  shared/hv_link.h). Test: host/tests/test_hv_link.c "drop_link: the stale
  reply isn't taken again" (doesn't build without). Bench: hv0.fault 9
  during a drop_link, and faults hv_timeout passes (HV_TIMEOUT_ERROR,
  stopped in 20 ms, 0.1 mm); mot_fb, ferror, encmon still pass.
  (2) 2026-12-03, found: not the drive. LinuxCNC's hm2 driver
  (src/hal/drivers/mesa-hostmot2/sserial.c, hm2_sserial_process_tram_read)
  copies a running channel's data into its pins without checking the
  channel's failed-transfer bit (the write path does). When the port restarts
  its first transfers fail ("local error 13 Communication error") and
  stbl.0.0.pos_fb got 9.7e32 (0x763F651B): LinuxCNC took it as the position,
  its command too, then the soft limit. Under plain HAL the restart had no
  failed transfers and pos_fb stayed right (brdmot tools/bench/
  sserial_restart.sh); in LinuxCNC (cmd_link, sampled with brdmot
  tools/bench/lcnc_sample.sh) it jumped. Sampling the port state showed
  the exact case: the first cycle in state 3 after the restart reads the
  data registers before any process-data DoIt: they hold the setup
  exchange, pos_fb, vel_fb and current all garbage, fault-count 0 (no
  failed-transfer bit). Fixed in LinuxCNC, brdmaker/linuxcnc branch 2.9.10
  43c78681b1 (hm2 sserial: pd_ready; also skip an unfinished DoIt and a
  failed channel). The bench Pi runs hostmot2.so and hm2_spix.so built
  from it (/usr/lib/linuxcnc/modules, the package's kept as
  *.so.pkg-2.9.10; a package upgrade overwrites them). Bench: faults
  cmd_link passes (link back: drive stayed off, amplifier fault). No
  automated test in LinuxCNC (hm2 hardware); stmbl's cmd_link is the test.
  Left: the link restart itself can push the drive's rt over 200 us
  (RT_TOO_LONG, below) when cmd_link runs after the others.
  That was the rt budget: fixed 2026-12-07 (the Yaskawa decode out of rt,
  rt max under LinuxCNC 156-181 us).
  (3) estop: the test read task_state at once; now it waits up to 2 s.
  Then the real cause: the bench chain (estop_latch, ok-out =>
  emc-enable-in) never saw a software E-stop: user-enable-out wasn't in
  the latch's ok-in, so emc-enable-in stayed true and LinuxCNC fell straight
  back to ESTOP_RESET (task_state 2): its E-stop acted like machine off.
  Fixed: `net estop-out iocontrol.0.user-enable-out => motion.enable
  estop-latch.0.ok-in` (hwtest/burnin, linuxcnc/config). Bench: faults
  estop passes (quick stop 54 ms, machine on refused in E-stop), mot_fb
  still passes. brdmot configs with the same gap: webui/mill/bench/mill.hal,
  hostmot2/own/docs/*/stmbl.hal (brdmot DEBUGNOTES).
  The "runner starts exited at once" flake: the drive was in RT_TOO_LONG
  (rt 198.7 us of 200, its HAL stopped, frt too: sserial frozen at
  connected 1, answering nothing), so hm2 found no remote and stmbl.hal
  failed at `net xposcmd` ("Pin hm2_7c81.0.stbl.0.0.pos_cmd does not
  exist", in ~/linuxcnc_debug.txt: the linuxcnc script sends its output to
  /tmp files it deletes). The rt has ~40 us of margin at rest with the
  sserial config and the Yaskawa encoder (160 us avg); the link restarts and
  test traffic pushed it over. Open: the rt budget (sim0, only for com_test,
  11 us in every pid-template drive; yaskawa_abs 39-51 us; adc0 39 us).

## 2026-12-02  hwtest ebrake assumed enc_fb0: wrong on the yaskawa_abs bench
- Area:    `hwtest/suite/hwtest.py` (ebrake_case)
- Status:  Fixed
- Symptom: (by reading) the scope channel `enc_fb0.pos` and the relink `fault0.mot_fb_error = enc_fb0.error` name a comp the SGMAH config doesn't load (yaskawa_abs0): the capture would keep its old channel and the fb case would leave mot_fb_error forced at 1 (no enable after).
- Cause:   written for the earlier incremental bench motor.
- Fix:     the angle is `fb_switch0.mot_fb_no_offset` (any feedback comp; sim: hv0.sim_pos), the link source is read before forcing and put back. ebrake now also runs on the sim (`run_hwtest.sh sim --phase-only ebrake`, passes); the yaskawa case itself needs the bench (not run: bench off).

## 2026-12-02  LinuxCNC enables the drive ~25 ms on a machine-on request in E-stop
- Area:    LinuxCNC 2.9 task (`emcTaskSetState(ON)` calls `emcTrajEnable` in any state); `hwtest/burnin*/*.hal`, `linuxcnc/config/stmbl.hal`
- Status:  Fixed (in the rigs' HAL)
- Symptom: hwtest/suite faults `estop`: in E-stop, a machine-on request (no reset) enabled motion and the drive (fault0.state 2 then 1, en_pid on 24 ms) before task saw the E-stop and turned it off again.
- Cause:   task passes SET_STATE through in ESTOP; motion enables until the next task cycle. Nothing in HAL gated the amp enable with the E-stop.
- Fix:     `iocontrol.0.user-enable-out => motion.enable` (motion refuses: "can't enable motion, enable input is false"). Test: `run_hwtest.sh sim --phase-only faults --only estop` (failed before: the enable watch triggered). brdmot's machine configs: check their E-stop chains the same way.

## 2026-12-02  Encoder monitor trips on the burn-in sim when conf0.l is the motor's wrong L
- Area:    `hwtest/burnin-sim/sim.txt` (hv0.sim_l 0.0049, conf0.l 0.023), `shared/comps/encmon.c`
- Status:  Note
- Symptom: faults `bus_ov` (20x inertia, high q current): FB_MON_ERROR during the acceleration, no encoder fault.
- Cause:   encmon's model takes conf0.l; the w L iq term of the d residual with L 4.7x wrong is ~0.4 of the back-EMF (thres 0.3). On a drive with a right conf0.l this doesn't happen.
- Fix:     the faults phase on the sim links encmon with `encmon0.l = hv0.sim_l`, `encmon0.r = hv0.sim_r` (run_hwtest.sh). A drive with encmon needs conf0.l measured right.

## 2026-12-02  No chopper, heavy axis: a quick stop sits at the max_dc_volt clamp and hardly brakes
- Area:    `shared/comps/fault.c` (scale from high_dc_volt to max_dc_volt), drives without a brake chopper (the bench)
- Status:  Known
- Symptom: faults `bus_ov` (sim): burn-in motor with 20x its inertia (a ~200 kg table on a 10 mm screw), machine off at 500 mm/s: the bus rises to 379.9 V and stays there, the current is scaled to ~0, the axis goes ~340 mm in the 1.5 s captured (a braked stop: ~2 mm). No fault, the F3's 410 V never reached.
- Cause:   the drive protects its caps, so the braking power is only the losses; the energy (~30 J) is twice what 540 uF take between 297 and 380 V.
- Fix:     hardware: a brake chopper (as 2026-10-18). The test asserts the protection (no F3 over-voltage, bus under max_dc_volt, slowing down).

## 2026-12-02  fault0.min_dc_volt links conf0.min_dc_volt, which doesn't exist (conf0.low_dc_volt is dead)
- Area:    `conf/template/pid.txt`, `mpid.txt`, `uf.txt`, `acvf.txt` (`fault0.min_dc_volt = conf0.min_dc_volt`); `src/comps/conf.c` (`low_dc_volt`, default 24 in conf.txt)
- Status:  Fixed
- Symptom: boot prints `not found: conf0.min_dc_volt` (and `fault0.max_vel_error`, `fault0.vel_error`: pins fault.c doesn't have); the undervoltage trip is fault0's own default 20 V whatever conf0.low_dc_volt says (faults `mains_loss`: HV_VOLT_ERROR at 20 V).
- Cause:   the template names a conf pin that was never there.
- Fix:     2026-12-02: the templates (pid, mpid, uf, acvf) link
  fault0.min_dc_volt = conf0.low_dc_volt, default 10 V (conf.txt; fault0's own
  default 10 too): enabled, and low enough for 24 V-bus drives. The dead
  fault0.max_vel_error / fault0.vel_error links are gone (fault0 has no
  velocity-error check). Test: host/tests/drive_undervolt.test (15 V no
  trip, 8 V HV_VOLT_ERROR; 2/5 before the fix: the limit read 20 V and 15 V
  tripped). Other dead links remain (conf0.l_ratio; mpid's pos_p/vel_p/vel_i).

## 2026-11-25  yaskawa_abs: 10-18 % frame errors only while enabled: a bad encoder cable (PWM noise)
- Area:    hardware (encoder cable), `src/comps/yaskawa_abs.c` (fault 2 after max_err bad frames)
- Status:  Fixed (cable replaced)
- Symptom: Second SGMAH-08A1 (S/N D0064A146820022) on drive 206E35A05631:
  the setup wizard's torque probe and id_mot stopped with fault 2 (mot FB
  error). 0 % frame errors with the drive disabled, 10-18 % the moment it
  was enabled, holding still; the rt time unchanged by enabling. CRC
  errors 0: the frames were cut short (res -4), each with 1-2 edge
  intervals of 14-16 ticks (normal ~10.5 / ~21) at the same place, ~1210-
  1240 ticks (~14.5 us) into the capture: a switching edge of the PWM,
  which runs in step with rt, inside every reply.
- Fix:     The user replaced the encoder cable: 0 % enabled
  (brdmot tools/bench/yab_enerr.py: frame errors disabled vs enabled), and
  the wizard then finished. No test possible (wiring). Check with
  yab_enerr.py when a Yaskawa axis faults with 2 only under power.

## 2026-11-25  yaskawa_abs: 6-9 % frame errors at rest with the smart-serial config
- Area:    `src/comps/yaskawa_abs.c` / rt load (conf: SGMAH + link sserial, adc0.fast = 1)
- Status:  Fixed (0 of 393 000 frames under LinuxCNC since 2026-12-07)
- Symptom: Drive 206E35A05631, the SGMAH soak config (brdmot
  commissioning/sgmah-08a1_2026-11-10/sgmah-soak.conf): 6-9 % frame errors
  with the drive disabled and LinuxCNC not running; the plain SGMAH config
  on the same drive and encoder 0 %. rt time ~157 / 188 us of 200. The
  4 h soak with it passed (the soak doesn't count encoder frame errors, and
  fault 2 needs 4 bad frames in a row). Measured before the cable above
  was found bad, so it may be the same cause: recheck with the new cable.
- Fix:     Open. 2026-11-26, new cable, second SGMAH's soak config: at rest
  0 %; moved from the USB console (brdmot tools/bench/yab_moveerr.py, the
  same config, LinuxCNC not running) 0.005-0.012 % up to 30 rev/s; the
  soak under LinuxCNC (smart-serial traffic) 0.36 % in 2 cycles (704
  frame_er, 1 noreply in 196283). So mostly LinuxCNC's smart-serial
  traffic. Not DMA priority (the capture stream is VeryHigh, sserial's
  High, other streams). Next: the frames' result codes and edges with
  LinuxCNC running (the soak over the smart-serial console, dumps over USB).
  Found by the soak's new feedback counters (hwtest/soak/soak.py
  fb_errors, test_soak.py); before them a soak passed with it unseen.
  Cause of most (dump = 2, the next bad capture, brdmot
  tools/bench/yab_baddump.py): the capture DMA read late, so an edge was
  overwritten before it was read: an interval of ~31 ticks, then 0 (a
  duplicate time), at fixed points of the reply (~1597, ~1722, ~691
  ticks): the rt loop runs in step with the smart-serial packets, so
  their bus traffic lands at the same moment every time. Fixed in the
  decoder: a lost mid-bit edge (1.25-2.25 bits, then ~0) is put back
  one bit (short-short step: half a bit) after (shared/yaskawa_abs.c;
  test host/tests/test_yaskawa_abs.c "an edge lost to a late capture":
  1237 of 2012 decoded before, all after). Soak: 0.48 % -> 0.018 %.
  Left: frames corrupt without a duplicate (the Python decoder fails on
  them too), ~1 in 5000 under LinuxCNC.
  2026-12-01: the rest is timing. Smart-serial's TX (UART4) is on DMA1
  with the capture, its RX (USART1) on DMA2 with the request's chips; the
  rt loop runs in step with its packets. yaskawa_abs0.tx_delay (a longer
  first TIM8 period) moves the request: 35-50 us is clean (40 and 45 us:
  0 of ~393000 frames), the template sets 42 (docs/yaskawa_abs.md has the
  sweep). Idle chips through the DMA first gave CMD_ERROR (DMA2 starved),
  and rebuilding them in rt gave RT_TOO_LONG. No host test (bus timing):
  the bench sweep, brdmot tools/bench/yab_delaysweep.sh.
  2026-12-07: with the decode moved out of rt the window moved: 48 us, 0
  of 393 000 under LinuxCNC (entry "tx_delay 42 -> 48").

## 2026-11-24  --load into a new drive: "no ack for line 1": showconf held back a last line without a newline
- Area:    `src/config.c` / `host/drive.c` (showconf), `shared/confident.h`, `conf/festo.txt`
- Status:  Fixed
- Symptom: New drive 206E35A05631, just flashed with f4.bin (whose config
  is conf/festo.txt): servoterm-cli --load aborted every time, "no ack for
  line 1 (appendconf #stmbl_motor ...), got: conf0.mot_fb_offset =
  -0.255adding #stmbl_motor ...". The backup lacked that last line.
- Cause:   conf/festo.txt ends without a newline, and the drive's console
  is line-buffered (newlib, _isatty 1): showconf's last line stayed in the
  buffer until the next '\n', the first appendconf's ack. The simulator's
  console isn't line-buffered, so its tests couldn't see it.
- Fix:     showconf prints a '\n' after a config that doesn't end with one
  (conf_show_needs_newline(), firmware and simulator). Test:
  host/tests/test_conf_append.c "showconf" (3 cases). On the drive: the
  load then went through and the backup has the line.

## 2026-11-24  hv_update: ERASE_FLASH repeated every tick; and its timeout never reached (16-bit counter)
- Area:    `src/comps/hv.c` (ERASE_FLASH), `shared/boot_logic.h`
- Status:  Fixed (the code faults; the board works since, see Open)
- Symptom: New drive 206E35A05631 (F4 and HV board on v0.9.18-207,
  2025-01-21), F4 flashed to master over DFU: hv_update FLASH_FAILED after
  12 s in ERASE_FLASH, twice. After the change below it hung in ERASE_FLASH
  for minutes.
- Cause:   (1) hv0 sent ERASE_FLASH every other rt tick until answered; old
  f3_boot versions start the erase again for every request they take in
  (DEBUGNOTES 2026-10-29: 11 s on the desk drive, 1.2 s on 207D35A05631).
  (2) After raising BOOT_ERASE_TICKS to 300000: ctx->timeout was a
  uint16_t, so the limit was never reached.
- Fix:     ERASE_FLASH sent once, then 15 s of listening before the next
  (boot_erase_send(), as CRC_CHECK's), FLASH_FAILED after 60 s; timeout a
  uint32_t, with a _Static_assert that BOOT_ERASE_TICKS fits it (fails the
  build on 16 bits: checked). Test: host/tests/test_boot_logic.c
  "ERASE_FLASH" (3 cases).
- Open:    with that, still no answer from this HV board, and none to
  hv_verify either (no bytes at all, hv0.dc_volt 0): the board is either
  unpowered or not linked. Its state before the first hv_update wasn't
  checked.
  2026-12-08: this drive's HV board runs v0.9.18-682 (hv0.fw_version 3 =
  fw_image), the bus reads 200 V and the fault and soak suites run on it:
  the update went through later. Nothing left open here.

## 2026-11-23  servoterm-cli / make update defaulted to /dev/ttyACM0: drive commands went to a PPK2
- Area:    `servoterm-cli/servoterm-cli.c`, `setup/su_link.c`, `Makefile` (update), `tools/ssflash.sh`, brdmot tools/bench
- Status:  Fixed
- Symptom: After a Pi reboot the Nordic PPK2 enumerated first (ttyACM0/1)
  and the drive came up as ttyACM2. A bench script wrote console text to
  ttyACM0: the PPK2 reset (a space is its RESET command, 0x20), switching
  off the encoder's battery supply. `make update` and servoterm-cli without
  -d would have sent the update to the PPK2 the same way.
- Cause:   `/dev/ttyACM0` as the default device everywhere.
- Fix:     `su_link_default_dev()`: the first STMBL console in
  /dev/serial/by-id, else ttyACM0 only when no by-id link names it as
  another device's (then refused, naming it). servoterm-cli uses it
  without -d; `make update` passes -d only with DEV=; ssflash.sh has no
  ttyACM0 fallback; brdmot's bench scripts use tools/bench/drive_port.py.
  Test: servoterm-cli/setup/tests/test_setup.c "default dev" (3 cases).
  2026-11-24: the hwtest tools had the same default (soak run_soak.sh /
  soak.py, suite run_hwtest.sh / hwtest.py, phasing.py, fbtest.py): now the
  first STMBL by-id console (the shell runners refuse without one). Used by
  the soak of drive 206E35A05631 (console by id, PASS).

## 2026-11-20  CI red since run 31: stale docs/components; runs 28 and 30: apt hung
- Area:     .github/workflows/ci.yml, src/comps/yaskawa_abs.c, docs/components (tools/comp_docs.py)
- Status:   Workaround
- Symptom:  CI failed on master from run 31 (26cf462) on: "not ok - docs/components is out of date
            (yaskawa_abs.md, README.md)". Runs 28 and 30 failed differently: "Install dependencies" /
            "Install toolchain" timed out after 15 minutes.
- Cause:    26cf462 added yaskawa_abs's req_n / req0..3 / req_crc pins (and moved the turnaround interrupt to
            priority 0) without running tools/comp_docs.py; the commits after it were docs only. The apt
            steps: a stalled mirror makes apt-get hang, not fail, so the three-try loop never got to its
            second try and the step's timeout ended the job.
- Fix:      comp_docs.py run; the six request pins described in the source (they showed blank). CI: each apt
            command under `timeout 240` with 30 s connection timeouts, so a hang is retried; dpkg repaired
            between tries; a check that the toolchain is there after the loop (it fell through quietly);
            pip bounded too. Test: `make -C host check` (comp_docs --check) is the test that caught it; no
            new test for the apt hang (it needs a stalled mirror): watch the next runs.
- 2026-11-26: not enough. Runs 42, 44 and 51 hung in all three tries (the mirror down for the whole 15
            min); run 49's `apt-get update` "succeeded" with no lists fetched (apt only warns), so the
            install found no packages. Now .github/ci-apt.sh: the .deb files kept in GitHub's cache
            (actions/cache, keyed by the runner image, restore-keys from an older one) and installed with
            dpkg, no mirror asked; only a miss fetches: `update --error-on=any`, from the second try
            archive.ubuntu.com instead of the Azure mirror, `-q` so the log says what failed. Tested here
            with a small package: a fetch, an install from the cache, a cache missing a package (fetched,
            the set complete again), a junk file in it (dropped).

## 2026-11-20  yaskawa_abs: the battery alarm is in header byte 1, and it latches
- Area:    `src/comps/yaskawa_abs.c` (header bits 8-15), docs/yaskawa_abs.md
- Status:  Fixed
- Symptom: On 11-19 byte 1 read `04` / `84` all day, which was taken first
  for "no flag", then for "bit 7 = battery checked OK". Both wrong.
- Cause:   Byte 1 = a 3-bit counter (top bits, counts up ~1/min after
  power-up, stops at 111) + 5 status bits: `11000` battery OK, `00100`
  after the battery was unplugged while powered. Reconnecting doesn't clear
  it (latched; it was clear the next morning after a night unpowered with
  the battery on). A 24 V cycle with the battery on cleared it on 11-20;
  on 11-19 one did not, after a power-up without the battery (turns lost).
  11-19's readings were all with the latch set. Byte 0 bit 0x20 (`a0`)
  is a low-battery warning, set below ~2.75 V (PPK2 sweep, 11-20): set in
  every frame before, so the bench cell is low. The turn count is lost
  between 2.4 and 2.2 V with no flag at all (header `a0 78` after).
- Fix:     yaskawa_abs decodes them: `bat_status`, `bat_fail` (status not
  0x18; the template linked it to fault0.mot_fb_bat, fault 21, until
  2026-11-25: absolute mode given up, a latched alarm blocked the wizard;
  now report only, test_setup "battery alarm is not a fault") and `bat_low`
  (byte 0 bit 0x20, warning). Test: host/tests/test_yaskawa_abs.c
  "battery bits" (real frames `80 84`, `a0 04`; fails to build without the
  fields). On the SGMAH with the motor running (brdmot yab_bat_run.py,
  PPK2 as battery): a battery cut gave bat_fail ~21 s later and fault 21
  stopped the drive; re-enable refused until a 24 V cycle. Also seen: the
  encoder load-tests its battery every ~6 min (100-640 uA pulses); the
  PPK2 may dip then and trip the alarm. A lost turn count has no flag.

## 2026-11-19  yaskawa_abs: frame errors 0-74 % depending only on code layout (turnaround behind frt)
- Area:    `src/comps/yaskawa_abs.c` (DMA2_Stream1 turnaround interrupt), `src/setup.c` (priorities)
- Status:  Fixed
- Symptom: Adding request pins to yaskawa_abs (no change to the default
  request) gave 1.3, 13, 21, 24 or 74 % frame errors, depending on small
  code changes. a1d3b626 gave 0 at the same shaft position. The fault comp
  flickered "Fault 2: mot FB error".
- Cause:   The encoder answers at once: when the capture starts, its preamble
  is nearly over, and a capture ~2 us late misses the flag (res -3 / -4).
  The turnaround interrupt (priority 1) waited whenever frt (priority 0,
  2.1 us every 50 us) ran. Whether the request's end fell into an frt run
  depended on how long rt took before starting it, so on code placement.
  a1d3b626 was lucky. Also, the capture was armed before its timer counted,
  so an edge in between got the time 0 (a dump showed 20 edges at 0).
- Fix:     The turnaround at priority 0, above frt (now 1). sserial,
  fanuc_tw and fanuci at 2, rt at 3, so every older order is kept
  (src/setup.c lists them). The capture is prepared in transmit(), and the
  timer starts before the capture is armed. Bench: 0 errors in 94 500 polls
  on the build that had 74 %. Smart-serial link tests pass with the new
  priorities (sserial0.reply_mode 1, hwtest/suite run hw-20261119-143152).
  No automated test: interrupt timing on the F4, not in the host simulator.
  The bench check is brdmot tools/bench/yab_rate.py.
  fanuc_tw's open "20 % sync errors" entry may be the same frt collision:
  its poll interrupt stays below frt (renumbered to 2); try it at 0.

## 2026-11-19  hwtest/suite --only: a pattern can pull in motion tests (machine on, program)
- Area:    `hwtest/suite/hwtest.py` (--only)
- Status:  Known
- Symptom: `--only LinuxCNC,smart-serial,power` meant to run the link tests;
  it also matched "smart-serial console traffic ... while the program runs",
  "capture scope over smart-serial: trigger on a rapid" and "power field
  under motion". Their helper switched the machine on, homed it and ran a
  program: on the bench that moved a motor (the SGMAH) under the burnin
  machine's settings, until a following error stopped it.
- Fix:     None in the tool. Check what a pattern matches before running on hw
  with another motor attached; the motion tests belong only with the
  burnin machine's motor.

## 2026-11-18  id_pmsm: the encoder index's jump counted as rotor travel (14 pole pairs read 11)
- Area:    `shared/comps/idpmsm.c` (state 2.2 pole pairs, 3.x psi coast)
- Status:  Fixed
- Symptom: Wizard suite, syn_torque_14p (14 pole pairs, j 0.01, friction
  1.2 Nm): 11 pole pairs, psi 0.065 Wb (true 0.35); the torque constant
  check stopped the wizard. It had failed so since before 11-16.
- Cause:   idpmsm reads the rotor's travel from pos_fb, fb_switch0's
  index-referenced position. It jumps once when an incremental encoder's
  index first passes (here -2 rad). In the 2 s pole pair window this rotor
  turns only ~7 rad, so the jump was 28 % (motors with fewer pole pairs
  turn further, and the rounding hid it). psi then used the wrong pole pairs.
- Fix:     travel_step(): a step no rotor makes in one cycle (> 0.1 rad and
  twice vel_fb's) is left out, in the pole pair window and in psi's coast.
  Test: host/tests/drive_id_pmsm_index.test (pp 11, psi 0.064 before; 14,
  0.341 now). The suite's syn_torque_14p passes all 18 checks.

## 2026-11-18  idjf (torque probe) scatters on the SGMAH: friction barely determined
- Area:    `shared/comps/idjf.c`, the wizard's mechanical step
- Status:  Open (scatter and failures fixed by repeating it; its friction still biased low)
- Symptom: The same motor, 8 probes: j 1.22e-4 .. 2.06e-4 (id_mot fits 1.0e-4),
  friction -0.0016 .. 0.015 Nm (id_mot: 0.026 .. 0.042). In one wizard run:
  j 2.06e-4, friction -0.0016. One probe ended with error 2 (travel over
  6 rad, the pulses lengthened to 0.32 s). The current limit (6 / 18.95 A)
  makes no difference.
- Cause:   (probably) The friction is small and the motor's cogging torque
  is of the same size. One pulse each way at whatever position the shaft
  stands sees different torques. The simulator has no cogging: within 8 %
  there.
- Fix:     None yet. The wizard still did well with the bad seeds (id_mot
  0.04 / 0.73 rad, j fit 9.9e-5). Ideas: repeat the pulse set at a few
  positions and take the median; clamp a negative friction to 0 (the wizard
  does).
- Also:    The simulator's two outliers (sgmph_01a1 j 2.1x, fanuc_b05_6000
  1.6x; known limits in run_wizard_sim.py) have another cause: damping. Their
  j / d (18 / 45 ms) is near the pulse length, and the fit j x = X - c h has
  no damping term (an ideal model reads 1.41x on sgmph_01a1 from that
  alone). Tried 2026-11-18: d as a fourth unknown. The four pulses alone are
  singular (mirror images); with the integrals also at half the pulse,
  least squares is exact on the ideal model, but in the simulator it gave
  j < 0 and d 9x. The likely reason is timing: these rotors reach ~300 rad/s
  in a 20 ms pulse, and a cycle's lag between the position and the measured
  torque is 0.06 rad of 0.4-2. Not kept. Next: account for that lag, or end a
  pulse at a speed limit.

- Update 2026-12-21 (brdmot #8): 5 wizard runs, one probe each: probe j
  1.24..1.62e-4, friction 1e-5..0.010 Nm (id_mot 0.036..0.040), 1 failed
  (error 2), and that run's id_mot started blind: following error 2.2 rad
  (0.5 otherwise). id_mot's own j 9.49..9.91e-5. Fix: the wizard probes up to
  3 times (each from where the last left the shaft) and takes the median of
  those that worked; blind only if none did. 3 runs: 9 of 9 probes, probe j
  1.40..1.48e-4, id_mot j 9.53..9.84e-5, following error 0.58..0.60. Wizard
  simulator (make -C host wizard): 727/727, known limits unchanged. The
  probe's j stays ~50 % high and its friction ~0 (static vs running friction
  at its low speeds?): seeds only, id_mot corrects both.
## 2026-11-18  Wizard --redo electrical: id_pmsm ran with the current feedforward, HV overcurrent
- Area:    `servoterm-cli/setup/su_steps.c` (su_build_config)
- Status:  Fixed
- Symptom: SGMAH, `--wizard --redo electrical` on the 11-16 session: fault 16
  (HV_OVERCURRENT_HW) during id_pmsm at 3.11 A. The same step passed on 11-16.
- Cause:   The config builder set `conf0.cur_ff = cur_ind = 1` once `mech.j`
  was in the session (e75f661c). `--redo` clears only the steps' done
  flags and keeps the old measurements, so id_pmsm's config had the
  feedforward. id_pmsm sets the current loop's r to the value it is
  measuring, and the r feedforward drove the current too high. The
  simulator suite never redoes a step, so mech.j never appeared early there.
- Fix:     The feedforward is set on `done.mechanical`, not on mech.j. Test:
  servoterm-cli `make check` ("no current feedforward while the mechanical
  step isn't done (a redo keeps mech.j)"; it fails before the fix).

## 2026-11-18  servoterm-cli --load: now and then a corrupted byte in the drive's echo (USB console)
- Area:    the USB console (F4 CDC), `servoterm-cli --load`
- Status:  Fixed (by dc5af7e7, merged 2026-11-18)
- Symptom: 3 of ~20 `--load`s on drive 207D35A05631 aborted with "no ack for line N".
  Once the echo had a corrupted byte: "adding link yaskawa_abs_\xef\xbf\xbdb0" for
  "link yaskawa_abs_fb0". Each time the load wrote nothing, and the next try worked.
- Cause:   Unknown. One byte of the drive's echo arrives wrong. It was not the
  "INFO: Disabled" message: the corrupted line came 2 s after the disable.
  It may happen on other replies too; only --load checks every byte.
- Fix:     The bytes are not bit flips but other bytes of the stream
  ('\n' -> 'o', 'c' -> 'l' in "conf0.polecount = 3"): unsent bytes in the
  USB send buffer overwritten by later text. That is "USB console: never
  write over unsent bytes" (dc5af7e7, from the debug-memory-checks
  branch; test_cdc_in). Bench, brdmot tools/bench/console_stress.py (a
  query 10 000+ times, every reply compared): 5acfae00 2 corrupted in
  10 000 idle, 20 in 20 000 with the motor running id_mot's fast profile
  (more console traffic and load: the race more likely); master (8c6d5dee)
  0 in 60 000 idle, and 0 in 20 000 under motion (2026-11-19, after the
  hv_update to fw 3). No stall in any run (every
  query answered). --load was safe throughout: it
  compares every echo and writes the flash only if all of them match.

## 2026-11-17  A following-error limit of pi or more never trips (pos_error wraps)
- Area:    `shared/comps/pid.c` (pos_error), `fault.c` (max_pos_error), configs
- Status:  Fixed (2026-11-18)
- Symptom: SGMAH, id_mot with idm0.max_err 6 (fault0.max_pos_error 6): the
  motor lost the track (idm0.err_max 3.14) and no fault 5 came.
- Cause:   pid0.pos_error = minus(cmd, fb) wraps to +-pi; fault.c compares
  |pos_error| with max_pos_error. A limit >= pi can't trip, and a motor
  that slips past pi reads a small error again. conf/weiler-spindle.txt
  sets conf0.max_pos_error = 5: effectively off. idm's err_max saturates
  at pi the same way.
- Fix:     fault.c follows the error through the turns
  (fault0.pos_error_turns: it adds each cycle's wrapped change, and starts
  again from pos_error while not enabled) and compares that with
  max_pos_error. pid is unchanged: it still pushes the shortest way. Test:
  host/tests/drive_pos_error_turns.test (the rotor held by friction, a 5 rad
  limit: fault 5; before, none). weiler-spindle's 5 rad limit now trips
  at 5 rad.

## 2026-11-16  Identification: the motor can lose the track (id_mot's fast run); what was found
- Area:    `shared/comps/idm.c`, `ids.c`, `conf/template/id_mot.txt`, `id_pid.txt`, the setup wizard
- Status:  Fixed (2026-11-18; three simulated motors are known limits, see 9)
- Symptom: Yaskawa SGMAH on the bench: id_mot's second run (10000 rad/s^2,
  94 rad/s) lost the track and pulled a lot of current. In the simulator,
  with a following-error limit added, most of the 36 wizard motors exceed
  1 rad in that run, and some in the gentle first run (an e240: pi rad).
  The old wizard had no limit, so this went unseen: the fit (measured torque
  and motion) stays right.
- Cause:   Several, found one by one (simulator, idm0.trip_* / err_max):
  1. idm and ids started moving while an incremental encoder was still
     phasing (0.37 rad at the start); fixed: `ready` (fb_switch0.state),
     `settle` 0.5 s, and they start from fb_switch0.pos_fb.
  2. The switch from autophasing's estimate to the exact angle at the
     index kicks the rotor (0.25-0.27 rad on a simulated e240, also with the
     plain config): a limit needs to be looser until then
     (fb_switch0.com_exact, idm/ids `max_err_ph`).
  3. out_rev = 1: the current fell short at speed (its own entry): fixed.
  4. pid's stiffness scales with its inertia: started small and blind, the
     loop is soft against friction; stiff fixed gains instead made the loop
     ring on others. With id_mot's model-free vel1 / vel2 the loop lags; made
     model-based, the fit drifted (j and f 30-80 % off).
  5. S-curve moves (idm `max_jerk`) bias the friction fit +30-45 % on four
     simulated motors.
  Tried and left out of the wizard: a torque-mode probe for friction,
  offset and inertia before id_mot (idjf, conf/template/id_jf.txt: within
  2-8 % / ~1-16 % on 35 of 38 simulated motors), stiff loops (15/150,
  30/300, 40/500), following-error limits 0.2 and 1 rad, sizing the second
  run's acceleration by friction: none kept every motor on track.
  On the SGMAH with the new firmware (7b5f9fe5): idm's gentle run (250
  rad/s^2, 25 rad/s, its loops 5 / 40) reached 1.42 rad following error
  from the wizard's small starting inertia (4e-5), 0.79 rad from the real
  one (1.1e-4): the soft loops alone lose most of a radian against
  friction. The wizard's verify step on the commissioned config: 0.0004
  rad holding, +-0.5 rad steps exact.
  6. **The main cause on the SGMAH (bench 2026-11-17): idm's adaptive
     inertia.** `pid0.j_mot = idm0.inertia`, adapted as
     `inertia += fb_torque * acc_cmd * dt^2 / ji`. That gain grows with
     acc_cmd^2: at the fast run's 6000 rad/s^2 it is ~500x the gentle
     run's, faster than the speed loop it scales. Scope
     (commissioning/sgmah-08a1_2026-11-10/runout/runout-inertia.csv): j
     swings 3.3e-4 -> 6e-5 -> 2.3e-4 -> 5.5e-5 within 20 ms. The pid's
     torque falls to ~0 while 36 rad/s behind, then fault 5 (0.5 rad); j
     reads 2e-6 to 4e-6 after the trip. The same run with
     `idm0.ji = 1e6` (j held at 1.1e-4) completes: largest error 0.29 rad,
     fit j 1.04e-4 (runout-jfrozen.csv).
     Fixed in part: idm `j_rate` (default 1/s) limits the estimate's change
     to j_rate times itself per second (test drive_id_mot_jrate: without it
     the simulated estimate ends at 5.7x, with it ~2x). SGMAH, the wizard's
     runs (5 / 40, no feedforward), 3 rad trip: the fast run completes, fit
     j 9.8e-5; the estimate holds steady through the accelerations
     (jrate-fast.csv) but creeps up to 3e-4 (3x) over state 1.3, so the
     acceleration feedforward overshoots: 1.03 rad. The gentle run: 1.47 rad
     at level 1 (soft loop against friction, 4).
     Tried and dropped (2026-11-17): set the inertia (and d, f, o) from the
     least-squares fit at the end of 1.2 / of each level and hold it in
     1.3, fits taken only if precise and excited (j a >= 2 f). The same
     SGMAH fast run, the same start (1.94e-4): held at the fit's 9.5e-5,
     1.3 lost the track (pi); adaptive (up to 3e-4), 1.03 rad. In the
     simulator with stiff loops: 0.43 vs 0.14 rad. pid0.j_mot scales the
     loop's gain: the drift up is the adaptive law stiffening a soft loop
     (and covering the current loop's lag), not the cause of the error.
     The gentle run's fit is biased, not noisy: 4.6e-5 (true ~1e-4) at a
     standard error of 0.7 %.
  7. The current loop on the SGMAH had no back-EMF feedforward
     (`conf0.cur_ind = 0`, `cur_ff = 0`). During a 6000 rad/s^2 ramp the
     integrator lags (psi pp acc ~1700 V/s against cur_bw r ~1220 V/(A s)):
     ~1.4 A short, measured torque half the command (runout-scurve.csv).
     With both on, measured torque follows the command (runout-curind.csv).
     But not during id_mot (2026-11-17): it removes the lag that drives the
     adaptive inertia up, and with it the stiffening the soft 5/40 loops
     rely on. SGMAH fast run (same start): 1.83 rad instead of 1.03. Wizard
     simulator, the second run's largest errors summed over 32 motors: 76
     rad instead of 35, many lost (pi); p50b's j and syn_servo_2kw's f out
     of tolerance. So the wizard sets them from id_pid on only.
  8. (2026-11-18) The blind start: idm's inertia starts low on purpose
     (5e-6 x the peak torque) and its friction at 0. The loops are stiff in
     proportion to the inertia, so they were soft against friction: the
     gentle run lost the track on every simulated motor and 1.47 rad on
     the SGMAH. Fixed: the wizard runs the torque probe idjf first and seeds
     idm's inertia, friction and offset. Simulator: the gentle run's summed
     largest errors went from 100 to 21 rad (3 of 32 still lose: their probe
     j 1.6x / 2.1x, or none on a 4e-7 rotor), the fast run's from 35 to
     25 rad; SGMAH gentle run 0.22 rad. Test: run_wizard_sim.py
     (probe_j / probe_f checks).
     Tried on top and dropped (simulator, largest errors summed over 32
     motors, gentle / fast run; probe seeding alone 21 / 25):
     - idm loops 15/150 with the inertia held, both runs: 7 / 35 (the fast
       run lost on the two motors whose probe j is 1.6x / 2.1x);
     - the same for the gentle run only, the fast run on idm's defaults:
       7 / 74 (16 lost).
     The soft 5/40 fast run needs the inertia the gentle run leaves, drifted
     2-3x above the true value: that is what stiffens it. Started at the true
     value it loses the track. The SGMAH disagrees in part: 15/150 held gave
     a fast run of 0.28 rad against 1.00.
  9. (2026-11-18) Why the true inertia lost: without the back-EMF feedforward
     the measured torque fell 35 % short in the ramps and 20 % at nearly
     steady speed (the integrator chases the rising back-EMF; simulated
     mitsu: 0.13 of 0.20 Nm, 0.095 of 0.12 against 0.08 Nm of friction),
     and the soft 5/40 loop's P term (vel_bw j) could not make up a 6 %
     friction error. An inflated inertia multiplied every torque. Fixed: after
     the probe both runs use cur_ff = cur_ind = 1, 15/150 and the inertia
     held. Simulator: summed largest errors 3 / 16 rad (probe seeding alone
     21 / 25), no run lost; SGMAH 0.055 / 0.54 rad. Test: run_wizard_sim.py
     mot_err1 (< 0.5 rad) / mot_err2 (< 1 rad), known limits: the two motors
     whose probe j is off (damping, see "idjf scatters").
 10. (2026-11-18) syn_micro (j 4e-7, 0.09 Nm peak): the probe found nothing.
     Its smallest pulse scale, idjf's min_dt 0.01 Nm, turned the rotor 6.6 rad
     in one 20 ms pulse, over the 6 rad travel. The wizard sets min_dt to
     1 % of the peak torque, at most 0.01: probe j +6 %, f -7 %; id_mot
     0.15 / 0.35 rad (was pi / 1.1). Test: run_wizard_sim.py syn_micro
     (its known limits removed).
- Fix:     The wizard keeps the old runs, now with fixes 1 and 3, and reports
  each run's largest following error; idm's limit, S-curve and the probe
  are available, off. Tests: drive_id_mot_start (ready, start position),
  drive_id_mot_tracked (limit, guard, S-curve), drive_id_jf (the probe),
  drive_rev_vel; the wizard suite 508/520 as before. Open: a way to keep
  the fast run on track on every motor (a smoother, lower excitation that
  still fits j; or tighter, model-aware loops), then a limit in the wizard.

## 2026-11-16  out_rev = 1: the F4 sent the F3 the speed unflipped (current short at speed)
- Area:    `src/comps/hv.c` (and the simulator's `host/hw/hv.c`), the F3's `ls.c` / `curpid.c`
- Status:  Fixed (F4 and simulator; real hardware not yet checked)
- Symptom: Simulated setup wizard: on motors whose phases come out reversed
  (`conf0.out_rev = 1`), the current fell short of the command in proportion
  to the speed (bench motor model at 94 rad/s: 0.133 A measured, 0.229 A
  commanded; another at 25 rad/s: 0.062 of 0.184 A, with 8.7 of 177 V used).
  The pid winds up, tracking at speed is poor, fast identification moves lost
  the track.
- Cause:   With rev, hv.c flips the q current and the angle it sends the F3,
  not the speed. The F3 advances the angle by that speed between packets
  (ls.c) and uses it in its current predictor for the back-EMF (curpid.c:
  indq = vel psi): the prediction errs by 2 vel psi / l dt and the current
  loop regulates the wrong current.
- Fix:     hv.c flips vel with rev too (the simulator the same). Test:
  host/tests/drive_rev_vel.test (fails without: 0.133 for 0.229 A). Real
  drives with out_rev = 1 should improve at speed: check one on the bench
  (the Delta bench config has out_rev 0).

## 2026-11-16  hwtest/phasing: once the HAL session did not come up after a drive reset
- Area:    `hwtest/phasing/phasing.py` (hal_start), hostmot2 after a drive reset
- Status:  Workaround (not reproduced; logged and retried since 2026-12-21)
- Symptom: Phasing suite on the Delta ECMA, drive 207D35A05631 (firmware
  5e477625): 1 case of 36 failed "HAL session did not come up". halcmd
  never saw the hm2 pos_fb pin within 20 s after the drive's reset. The
  drive was never enabled in that case. The case before and the 11 after
  ran normally.
- Cause:   Not known: a halrun / hm2_spix start that hung or failed once
  (its output goes to /dev/null).
- Fix:     Open: log halrun's output into the run directory, and retry the
  start once before failing the case.

- Update 2026-12-21 (brdmot #7): not reproduced in 40 drive resets + HAL
  starts on the SGMAH drive (each up in 0.6 s; ~/bench-issues/phasing-
  halstart-2026-12-21). Likely hm2's probe losing a reply after the reset (no
  remote, no pins), fixed in the 2.9.10 hm2 2026-12-17 (brdmot #1). phasing.py
  now keeps halrun's output per case (halrun-NNN.log) and tries a start once
  more before the case fails.
## 2026-11-10  id_mot: a step of up to pi rad at enable (fb_switch aligned to the wrong command)
- Area:    `conf/template/id_mot.txt`, `shared/comps/fb_switch.c`
- Status:  Fixed (id_mot); Open (id_pid?)
- Symptom: Setup wizard, Yaskawa SGMAH on a 200 V lab supply limited to 1 A:
  the mechanical step's first, gentle id_mot run (250 rad/s^2, 25 rad/s)
  ended in fault 11 twice, the bus at 18-20 V. By hand, with the current
  capped at 6 A (tools/bench/idm_probe.py in brdmot): pid0.pos_error was
  -2.23 rad at enable and took ~0.3 s to close. The rest of the run drew
  0.2 A.
- Cause:   With track_fb 0, fb_switch shifts its pos_fb while disabled so
  that it equals cmd_pos at enable. pid.txt links cmd_pos to
  reslimit0.pos_out, LinuxCNC's command chain (0 on the bench). id_mot
  makes the position loop follow idm0.pos_cmd instead: 0, or where idm's
  last run ended. With absolute feedback the shaft rests anywhere, so the
  loop got a step of up to pi rad and drove the peak current at it (18.9 A
  configured: ~650 W of copper loss, the supply collapsed).
- Fix:     id_mot.txt links fb_switch0.cmd_pos = idm0.pos_cmd. Test:
  host/tests/drive_id_mot_start.test (the shaft at 2.5 rad: max pos_error
  1.57 rad before, 0.036 after); drive_id_mot still fits j, d, f.
  Open: id_pid has the same pattern (pid0.pos_ext_cmd = ids0.pos_cmd), but
  the same link there made ids tune vel_bw 77 instead of 500
  (drive_id_pid.test): left as it was; watch the wizard's tuning step.

## 2026-11-10  yaskawa_abs: 3-5 % frame errors once the motor was wired (a late edge); bad sound in id_mot
- Area:    `shared/yaskawa_abs.c`
- Status:  Fixed (decoder, the rt cost); Open (the line)
- Symptom: Commissioning the SGMAH-08A1 (wizard): id_mot made a very bad
  sound. yaskawa_abs0.frame_er 78148 of 2.24 M polls (3.5 %), and 5 % with
  the drive disabled at that shaft position. Earlier, at another position,
  it was 0.008 %.
- Cause:   Captures (`dump`) of the failing frames show two edges with the
  same timestamp. A short half-bit right after a long one arrived ~10 ticks
  (120 ns) late, on top of the next edge (intersymbol interference: the
  line hasn't settled after the long level). Moving that edge back half a
  bit gives a CRC-good frame. It depends on the bit pattern, so on the
  shaft position. Every bad frame held the last position, and the jump on
  the next good one made velocity spikes: the sound.
- Fix:     The decoder reads a long interval followed by a near-zero one
  (< 1/4 bit) as two shorts, or as a short in the short-short step; the
  CRC still checks the frame. Bench: 1 frame error in 52 000 at the same
  position. Test: host/tests/test_yaskawa_abs.c, the two failing bench
  captures (both fail without the fix).
  The decode then cost ~45 us on the wizard's config, and with id_mot rt
  stopped (RT_TOO_LONG, 198 us). Measured on target in rt (DWT cycles, a
  temporary bench): 7400 cycles a frame. Not flash wait states: the same
  code from RAM took 11500, and neither -O2 nor the buffers in SRAM2 helped.
  The bit loop kept its counters and limits on the stack. Rewritten for
  registers: the 21-tick timing a constant (inlined), sentinel edges
  instead of bounds checks, plain differences (the timer starts at 0 for
  each capture: no wrap), bytes through a pointer, a sentinel bit for a
  full byte; the fields by `rbit` instead of bit by bit. Now 4400 cycles;
  yaskawa_abs 37.6 us of rt (was 56), rt 149 / 151 us at most on the
  wizard's config (was 167 / 170). Two tries that were slower on target:
  a branch-free two-pass version (9600) and a chip stream (15300).
  Open:
  - The line itself: a scope on Z+/Z- at FB0, and its termination.
  - The HV supply (lab, 1 A limit) collapsed to 18 V in the second id_mot
    run: fault 11.

## 2026-11-10  yaskawa_abs: no frame at all (the decoder waited for a long preamble)
- Area:    `shared/yaskawa_abs.c`
- Status:  Fixed
- Symptom: First run on the SGMAH-08A1A61D (drive 207D35A05631): replies came
  (~200 edges each), but every poll counted a frame error.
- Cause:   The decoder synced on 8 long intervals in a row (the preamble).
  The drive starts listening when its request is out, and by then the
  encoder's preamble is mostly sent: a capture (`yaskawa_abs0.dump`)
  began a bit or two before the flag. A run of 9 inside the data was taken
  for the preamble instead, and no flag followed.
- Fix:     Sync on the first long interval (both its edges are mid-bit). If
  no flag follows in the first 48 bits, try again from the next long
  interval, up to 3 times. Test: host/tests/test_yaskawa_abs.c, the bench
  capture plus replies with 0-19 preamble bits and a stray edge first.
  The old rule fails 361 of these checks.

## 2026-11-10  yaskawa_abs: RT_TOO_LONG (the decode 57-80 us, the request busy-waited)
- Area:    `src/comps/yaskawa_abs.c`, `shared/yaskawa_abs.c`
- Status:  Fixed
- Symptom: With pid and pmsm loaded, rt stopped (`hal`: RT_TOO_LONG, 198 us)
  as soon as frames decoded. Before that it was during a firmware update:
  fwup's flash writes (+18 us) on top of yaskawa_abs's 72 us.
- Cause:   The decode alone took 57 us: the edges went to a bit array, then
  a separate HDLC pass. A failed reply cost up to 80 us, because each new
  sync attempt ran over the whole capture again; this happened in bursts
  after a reset. The request (14 us) was sent by busy-waiting for the DMA.
- Fix:     Edges to bytes in one pass. The flag search ends after 48 bits,
  and there is no new sync attempt after the flag. A table CRC. The
  request goes out by DMA while rt decodes the previous reply, and the
  DMA's interrupt turns the line around into the other of two capture
  buffers. Bench: 46 us average, 52 us at most; rt 155 / 162 us at most, over
  4 resets, and through `make update`. Pins us_col / us_dec / us_tx. Test:
  host/tests/test_yaskawa_abs.c (decode and CRC); the timing has no host
  test (it needs the F4). Still open: with id_mot (commissioning). With
  fanuc_tw, id_mot added ~40 us.

## 2026-11-10  servoterm-cli --update hangs for ever on a drive whose rt stopped
- Area:    `servoterm-cli/servoterm-cli.c` (fw_update)
- Status:  Fixed
- Symptom: `make update` with yaskawa_abs loaded sat at ~18 KB for 17
  minutes, with no message.
- Cause:   rt had stopped (RT_TOO_LONG), so fwup's queue was never
  programmed. The drive answered each window "fw busy" plus "fw err -3 at
  GOT". That counts as "no progress, again", with no limit.
- Fix:     Give up after 15 s without progress: "the drive stays busy ...
  (`hal`: RT_TOO_LONG?)". Test: host/tests/test_servoterm_update.py, a fake
  drive on a pty answering as fwstage does with its queue full. It times
  out at 60 s without the fix.

## 2026-11-10  RT_TOO_LONG leaves fault0.fault at 0
- Area:    `shared/hal.c`, `src/main.c`, `shared/comps/fault.c`
- Status:  Fixed
- Symptom: rt stopped (RT_TOO_LONG, `hal`), and `fault0.fault` still read 0.
  Only `hal` showed it.
- Cause:   fault0 runs in rt: once rt stops, nothing updates it. hv0 stops
  too, so the HV board sees the F4 gone and brakes.
- Fix:     2026-12-08: a fault code RT_STOPPED_ERROR (23), set by fault0's
  rt_stop when rt stops for an overrun or an unfinished run
  (RT_TOO_LONG, FRT_TOO_LONG, MISC_ERROR); every stop path now sets the
  HAL state before stopping, so rt_stop sees why (hal_stop_with,
  hal_error, the two in src/main.c). The web console names it ("drive rt
  stopped (overrun)", help entry drive-hal-error), hwtest reads common.h,
  the soak's list has it. No STMBL_FW_VERSION bump: only the console names
  it, and an older console shows the number (bumping would have forced an
  hv_update of every HV board for it). Test: host/tests/test_hal_stop.c
  (rt_stop sees RT_TOO_LONG / FRT_TOO_LONG / MISC_ERROR; 3 fail with the
  old order). Bench: dec_irq 0 + reply_mode 0 under smart-serial traffic
  overran (200.35 us): fault0.fault 23, last_fault 23.

## 2026-11-15  "HV CRC error" (fault 8) is never raised
- Area:    `src/comps/hv.c` (the F3 link), `shared/comps/fault.c`
- Status:  Known
- Symptom: brdmot's console help lists the drive faults; HV CRC error can't occur on this firmware.
- Cause:   the line that would set it is commented out in hv.c: a bad packet from the HV board is counted
  (`crc_error`) and dropped; enough of them in a row end as "HV timeout" (fault 9).
- Fix:     none needed: the console's help says that a CRC problem shows as HV timeout. If CRC errors should fault
  on their own, that's a decision (with a test) for hv.c.

## 2026-11-14  stmbl_arm built from mixed objects after a header change (empty drive library path)
- Area:    `host/arm/lcnc/Makefile` (the LinuxCNC module stmbl_arm), `host/arm/Makefile` (arm_sim)
- Status:  Fixed
- Symptom: brdmot's `make test-hmi`: "armcore: dlmopen : ...: cannot read file data", "bad line: drive 1
  j1.conf": stmbl_arm saw an empty `lib=` although the INI and even a literal path gave it one.
- Cause:   the rules listed headers by hand and missed some: after geom.h and tool.h grew (dock obstacles,
  dockvia), make rebuilt geom.o / tool.o / plant.o / changersim.o but kept armcore.o and stmbl_arm_rt.o with the
  old struct layouts; the module then wrote past its structs (the library path among the victims). The session
  hook's LinuxCNC restore installs this build, so it came back after a restart.
- Fix:     `-MMD -MP` and `-include *.d`: gcc's own header lists. arm_sim depends on every shared/robot header.
  brdmot's linuxcnc/arm* modules the same. Test: host/tests/test_arm_makedeps.py (make -n -W <header>: every
  object that includes it rebuilds; it failed on the old Makefile: geom.o alone; skipped without LinuxCNC).

## 2026-11-14  Tool docks as obstacles for the guard (shared/robot geom.c); `dockvia`
- Area:    `shared/robot/geom.c` / `geom.h`, `tool.c` / `tool.h`, `host/arm/plant.c`
- Status:  Fixed
- Symptom: brdmot's ARC Mate: the docks (stands, docked tools) were only in the console's drawing; armguard's
  collision prevention didn't know them.
- Cause:   the cell had no obstacles for them; the tool table's dock lines were read only by tool.h.
- Fix:     a dock line adds its stand and the tool standing in it as obstacles tagged `dock T`; they count
  unless T is mounted or `gm_world.dock` (the dock being worked at) is T; `dock -1` (the plant): none.
  `dockvia dx dy dz` in the tool table: where tool changes pass in front of the docks (not `changer`: host/arm's
  changersim reads that). Tests: tests/robot/test_robot.c (dock obstacles, dockvia); brdmot `make test-tool`.

## 2026-11-13  Velocity observer ignores the load inertia (`conf0.j_sys`)
- Area:    `shared/comps/vel.c`, `conf/template/pid.txt` (`vel1.j = conf0.j`), `conf/template/obs_load.txt`
- Status:  Workaround (opt-in `link obs_load`; the default is unchanged)
- Symptom: On a loaded axis the observer's estimate is off by up to 6.7 rad/s on 1000 rad/s^2 ramps (burn-in
  motor + 5x inertia, stiff coupling, host sim), and id_pid leaves vel_d at its bound 1.
- Cause:   vel1/vel2 predict torque / j (motor only), while pid0 splits at j_lpf (j + j_sys below it); between
  the observer's 50 Hz and j_lpf the prediction is (j + j_sys) / j too high.
- Fix:     vel.c pins j_sys, j_lpf (the same split as pid0; 0: as before). `link obs_load` links them: estimate
  3.6 rad/s, id_pid finds vel_d 6.7, following error 0.032 -> 0.022 rad rms (a light soft load: 0.016 ->
  0.024). Not the default: gains tuned with the old observer went into a 12 Hz limit cycle with the new model,
  and the simulator machines (host/mill, portal) set j_sys with gains tuned without it. Re-run id_pid after
  linking it. Test: host/tests/vel_obs_load.test (6.7 on the old vel.c). Bench: try on a loaded axis.

## 2026-11-13  A fresh container lacks libGLU for gmsh (`make -C host check` fails at test_step2cell.py)
- Area:    host check environment (`tests/robot/test_step2cell.py`, gmsh)
- Status:  Workaround
- Symptom: `OSError: libGLU.so.1: cannot open shared object file`, make check stops.
- Cause:   gmsh from pip loads libGLU; the session image doesn't have it (CI installs it).
- Fix:     `apt-get install -y libglu1-mesa`.

## 2026-11-12  encf: request from the frt timer (`encf0.req_sync`), unproven here
- Area:    `src/comps/encf.c`, `src/main.c` (TIM_SLAVE_HANDLER), `shared/encf_req.h`
- Status:  Open
- Symptom: The rt code starts a few us of jitter after the timer edge, so the
  encoder's latch time (on the request) jitters with it. stmbl_freak's α3:
  vel noise above 200 Hz 0.14 -> 0.105 rad/s, iq 0.45 -> 0.37 A with req_sync.
- Cause:   rt writes SPI3 itself. TIM_SLAVE (TIM2, frt, priority 0) counts
  TIM_MASTER (TIM4), which triggers the ADC that paces rt, so its next update
  after rt is always at the same time after the edge.
- Fix:     `encf0.req_sync = 1` arms the word; the frt interrupt sends it
  first thing. `req_phase` shows TIM_SLAVE's count at arming. Default 0
  until a bench run here: compare vel1/iq noise and `sserial_advance.py`'s
  pos_advance with 0 and 1 on the α2/3000, then make 1 the default if it
  helps. Tests: host/tests/test_encf_req.c (mailbox), check_encf.py 6-9
  (wiring; they fail on the sources before).

## 2026-11-11  FANUC α: what id_* reads against the datasheet (stmbl_freak)
- Area:    `conf/fanuc_a2-3000.txt`, `host/tests/motors.py`
- Status:  Note
- Symptom: stmbl_freak's commissioned α3/3000 and α6/3000 (annotated
  `[plate]`/`[id]`) differ from FANUC's datasheet in a steady way.
- Cause:   psi 0.91 x the datasheet; r 1.16 x (cable, warm winding); j
  1.16 x, 1.29 x with the brake; Ld < Lq (mtpa pays); L/R ~3-6 ms.
- Fix:     Used as the expected values in the α2/3000 starting config (not
  commissioned yet, so not on hardware). host/tests/test_motor_table.py
  checks its derived lines and that motors.py rows match their configs;
  motor_fanuc_a2_3000.test (autotune), soak and ebrake run it.

## 2026-11-11  A stale `__pycache__` hid an edit to `host/tests/motors.py`
- Area:    host python tests (`tests/motors.py` is imported)
- Status:  Known
- Symptom: After editing and reverting a motors.py value within one second,
  `make check` still saw the edited value.
- Cause:   Python's .pyc check compares source mtime (in whole seconds) and
  size; the revert kept both, so the stale .pyc was used.
- Fix:     `rm -rf host/tests/__pycache__` after quick scripted edits. Not a
  problem for edits made by hand.

## 2026-11-09  One `pid0.vel_error = -inf` read in a soak (garbled, or real?)
- Area:    `shared/comps/pid.c`, the USB console
- Status:  Open (watching: the soak now checks it, 2026-12-21)
- Symptom: Verification soak (hwtest/soak/runs/fanuc-desk-20261109-151226),
  betaiS on fanuc_tw: one sample of 3350 read `pid0.vel_error = -inf`
  (121.6 s, just after a stop at -6 rad, dc 208 V); the rest at most 3.4
  rad/s. No fault, no saturation, the position error 0.004 rad there.
- Cause:   Not known. The same console garbled a reply once that day
  ("fault0.fault = 0.1"), but "-inf" is an odd garble.
- Fix:     Open: watch for it (scope or a min/max pin on pid0.vel_error) over
  a longer soak before trusting it either way.

- Update 2026-12-21 (brdmot #7): the soak reads pid0.vel_error every health
  check and, on any non-finite reading, reads that pin 3 more times at once
  (event `nonfinite`, counted in the summary): real if it stays, garbled if
  not. Test: hwtest/soak/test_nonfinite.py (a fake console).
## 2026-11-09  hv_update on a v207 HV board: no code difference found; long bootloader ops?
- Area:    `src/comps/hv.c` (hv_update), `f3_boot/src/main.c`
- Status:  Fixed (2026-11-19, the F4 side alone, on drive 207D35A05631)
- Symptom: The desk drive's v207 HV board (2026-11-05): erase acked after
  ~11 s (2 s of flash), then no write acks (FLASH_FAILED in 0.4 s).
- Cause:   Not the bootloader's protocol or the image layout: the v207
  bootloader (read from the board's saved flash) looks for the header at
  0x08004188 as master's does, master's image has image_crc / image_size
  first there, and the only f3_boot change since (4e09e2e5) writes the
  packet CRC's start as `&buf + 1` for `&buf.header.slave_addr`, the same
  word. Suspect: hv0 repeats ERASE_FLASH every second rt cycle until acked;
  if the bootloader erases again for every one it takes in, it is still
  erasing when SEND_APP starts, and the writes time out (10 rt cycles).
- Fix:     Open: try hv_update against master's bootloader (the desk
  drive's HV board has it since the DFU fix); if it fails the same way,
  send ERASE_FLASH once and wait for its ack, and give SEND_APP's first
  write a longer timeout.
  2026-11-10, drive 207D35A05631 (HV board v207, bootloader
  v0.9.18-207-ga779298d, 2025-01-22): erase and all writes acked, then
  FLASH_FAILED at CRC_CHECK, and the board stayed in its bootloader. DFU
  dump before reflashing (~/stmbl-firmware/newdrive-207D35A05631/
  f3-flash-stuck-20261110.bin):
  - The app area equals obj_hvf3/hvf3.bin byte for byte, and its STM32 CRC
    is 0.
  - The bootloader's binary checks just what its source says: image_size
    at 0x0800418C, the range, HAL_CRC_Calculate over the app, OK if 0.

  So it most likely sent OK, and the F4 didn't get it. New suspect, for
  this and the erase case: the bootloader handles a packet inside its TIM8
  interrupt, and the CRC over 113 KB (ms) or the erase (s) blocks there.
  Meanwhile hv0 keeps sending a request every other rt cycle. The F3's
  USART may then overrun (ORE is never cleared, the code is commented
  out), and the one late reply arrives at a random point in the F4's
  receive. A bootloader deaf from then on would explain why it never
  takes the DO_RESET and stays put.
  Next:
  - hv_update on this board, now on master's bootloader (same code: if the
    timing is it, that can fail too).
  - Then hv0: send ERASE_FLASH and CRC_CHECK once and only listen until
    the reply comes.
- Also:    2026-11-11, from stmbl_freak (which fixed this): f3_boot erases a page at a time and skips blank pages,
  so a repeated ERASE answers in ms instead of erasing all 56 pages again; hv_update allows 12 s for the erase
  (BOOT_ERASE_TICKS, was 4 s) and sends CRC_CHECK once, then listens 100 sending ticks (a request every tick
  re-armed the receive and could lose the answer: the old-bootloader CRC_CHECK entry below may be the same).
  shared/boot_logic.h; tests host/tests/test_boot_logic.c, host/tests/check_boot.py. Needs the new f3_boot on
  the HV board (`make f3_boot_btburn`, DFU) and a bench hv_update to close.
- Result:  2026-11-19, drive 207D35A05631: F4 on master (a1d3b626, fw 3), HV
  board still on its bootloader from the 11-10 DFU recovery (the old code,
  no page skipping). hv_update with the new F4 side: SEND_TO_BOOTLOADER,
  ERASE_FLASH (1.2 s), SEND_APP, CRC_CHECK, SEND_TO_APP, SLAVE_IN_APP in
  18 s; hv=3. Also after a 24 V power cycle; motor verify and id_mot runs
  fine. So the board's CRC answer had been lost to the repeated requests:
  sending CRC_CHECK once and listening fixes it. Once at the switch to the
  new application: fault 11 (HV volt error; the bus not yet reported),
  cleared by the next enable. The new f3_boot (page skipping) is still
  untested on hardware; it matters for the slow erase seen with the v207
  bootloader (11 s on the desk drive). Log:
  ~/stmbl-firmware/newdrive-207D35A05631/hvupdate/.

## 2026-11-09  fanuc_tw: the request with interrupts on, 20 % sync errors: causes ruled out
- Area:    `src/comps/fanuc_tw.c` (transmit_and_listen)
- Status:  Open
- Symptom: Turning the line around from the TX DMA's complete interrupt
  instead of a busy wait (2026-11-06) gave 20 % sync errors, also at
  interrupt priority 0.
- Cause:   Not found. Ruled out: nothing writes GPIOD's ODR by read-modify-
  write, nothing else changes GPIOD's MODER at run time, the only other
  priority-0 interrupt is frt (2-5 us) and USB is at 15: not enough to miss
  the encoder's 8.4 us reply delay.
- Fix:     Open (low priority): the request goes out with interrupts off
  (~5 us of rt a cycle). Next step would be timestamping the turnaround
  against the reply's first edge.

## 2026-11-09  encmon near its trip level (FANUC betaiS, soak): low speed near min_bemf, and fanuc_tw's lag
- Area:    `shared/comps/encmon.c` (thres 0.30, trip_time 20 ms), `conf/template/encmon.txt`, setup wizard
- Status:  Fixed
- Symptom: The 10 min soak with encmon linked (hwtest/soak/runs/fanuc-desk-20261109-140105):
  PASS, no trip, but encmon0.max_ratio 0.41, first over 0.30 in the first
  fast moves (150 rad/s, 2000 rad/s^2, 2.9 A). The encmon test at 100 rad/s
  saw 0.15 with the right offset.
- Cause:   Not known: the residual grows with acceleration (the delay
  between the F3's frame and hv0.pos, encmon0.delay 0.12 ms, or l * di/dt
  at 2.9 A?), with the offset right (0 deg el.).
- Fix:     Partly: fanuc_tw's position is the reply to the previous rt
  cycle's request, ~0.2 ms older than a resolver's. Sweep of encmon0.delay
  in the same fast moves (75 s each, twice): 0.12 ms 0.22, 0.32 ms 0.17-0.19,
  0.52 ms 0.18, -0.08 ms 0.34 (16 ms over the trip). encmon0.delay =
  0.00032 for fanuc_tw (conf/fanuc_bis4-4000*.txt, the wizard). The soak's
  0.41 didn't show in the sweep. The second soak with 0.32 ms
  (hwtest/soak/runs/fanuc-desk-20261109-144743): worst 0.38, and its log
  shows when: at the ±0.5 rad moves (~20 rad/s, 0.1-0.2 A), just above
  min_bemf (5 V, ~15 rad/s on this motor), where a fixed ~2 V voltage error
  (dead time, offsets) is a large part of the back-EMF. Bench
  (encmon_min_bemf.py in fanuc-desk-20261109-144743): small moves at
  min_bemf 5 V 0.37 (2.6 ms over the trip), at 10 V 0.22; a 30 deg el.
  offset error with 10 V still trips (fault 18). Now the wizard sets
  min_bemf to 15 % of the back-EMF at top speed (5 V at least; 10.5 V on
  the bench betaiS), the betaiS configs 10 V.
  Tests: the bench scripts (encmon_delay_sweep.py in fanuc-desk-20261109-140105,
  encmon_min_bemf.py); no host test (the simulator has no dead time); the
  wizard simulator runs every motor's verify with it.

## 2026-11-06  webui/mill: a drive streaming its scope was never polled (versions, values)
- Area:    `webui/mill/server/drives.py` (DriveLink.feed / tick)
- Status:  Fixed
- Symptom: The new config check never started on the simulated drive:
  `l.ver` stayed None. The link only asks (`version`, the card's pins) when
  the console has been quiet 150 ms; the drive's term0 scope stream (0xFF +
  8 bytes, 250 frames/s) kept it busy. The real drive's HV board streams the
  same through hv0 all the time (DEBUGNOTES below).
- Cause:   feed() counted every byte as the drive talking.
- Fix:     feed() drops scope frames (0xFF and the 8 bytes after it; text
  never has 0xFF) before the lines and before last_rx. Test: test_millweb
  DriveWaves (fails without), ConfCheck (end to end on stmbl_host).

## 2026-11-06  encmon catches a wrong commutation offset at the first enable (FANUC betaiS)
- Area:    `shared/comps/encmon.c`, `conf/template/encmon.txt`, setup wizard
- Status:  Note
- Symptom: —
- Cause:   Bench, betaiS 4/4000 #2 on fanuc_tw (hwtest/soak/runs/encmon-fanuc-*):
  offset 0 el. quiet over 3 enables (max ratio 0.15 of the 0.30 trip), 10 deg
  quiet (0.33 under 20 ms), 30 / 115 / 180 deg fault 18 at the enable.
  conf0.mot_fb_offset is mechanical (x pole pairs in fb_switch): the two
  betaiS offsets (+1.560 / -1.582) are pi apart, 4 pi electrical: the same
  angle, FANUC aligns the encoders; either config runs either motor.
- Fix:     The wizard links encmon into every final config and its verify
  step reports encmon0.max_ratio (fault 18 there: "the offset or the motor
  data don't fit"); conf/fanuc_bis4-4000*.txt link it. Test: the wizard
  simulator (host/tests/run_wizard_sim.py) runs every motor's verify with it.

## 2026-11-06  Repo motor configs a drive refuses: comment lines over 52 characters
- Area:    `conf/*.txt`, servoterm-cli --load, webui/mill driveconf (LINE_MAX)
- Status:  Fixed
- Symptom: `servoterm-cli --load` of conf/fanuc_bis4-4000-2.txt (+ encmon):
  "line is 74 chars, max 52", drive not touched. sew_cmp40m.txt the same.
- Cause:   The drive's console takes 63 characters a line, "appendconf "
  included, comments too; the configs were written by hand with long
  comment lines (the wizard's own output fits).
- Fix:     Comments rewrapped to 52 (sew_cmp40m, fanuc_bis4-4000, -2,
  haas_spindle_slip_uf). Test: host/tests/test_stmblconf.py
  test_every_config_fits_the_drives_line_limit (fails on the old files).

## 2026-11-06  FANUC 2-wire frame: bit 6 is the battery alarm
- Area:    `shared/fanuc_tw.c` (F2W_BAT_BIT), `src/comps/fanuc_tw.c` (bat_fail)
- Status:  Note
- Symptom: —
- Cause:   Bench, desk drive, betaiS 4/4000 #2 after a night on the battery
  alone (referenced, turns kept): pulling the battery with the encoder
  powered set frame bit 6 (w0 bit 5; trace w0 ..05 -> ..25), nothing else;
  plugging it back bounced it for ~30 ms, then it stayed 0. Position and
  bit 68 untouched. As 4-wire's "bit 5 = battery fail" plus the start bit.
  After a night without battery (2026-11-05) it read 0: it reports the
  battery now; bit 68 reports the position lost.
- Fix:     Pin `fanuc_tw0.bat_fail`. Test: host/tests/test_fanuc_tw.c
  "battery alarm" (frames from the traced words). Then (owner's choice) a
  fault: bat_fail and nref keep the drive from enabling, the battery alarm
  stops it (fault0.mot_fb_bat / mot_fb_nref, faults 21 / 20; template
  fanuc_tw_fb0). Test: host/tests/mot_fb_nref_bat.test. STMBL_FW_VERSION not
  counted up: the codes are appended, an older console shows the number,
  and a count-up would make every HV board need hv_update for nothing.

## 2026-11-05  The scope stream on the USB console (900 bytes/s): the LV board's term, by design
- Area:    `shared/comps/term.c` (cdc_tx), `src/usb_cdc.c`
- Status:  Known
- Symptom: A raw reader on /dev/ttyACM0 (the fanuc_tw soak script) gets
  `FF 80 80 80 80 80 80 80 80` a hundred times a second, also idle.
- Cause:   First taken for the HV board's term (wrong). Bench 2026-11-09:
  `term0.send_step = 0` on the LV board stops it, `hv term0.send_step = 0`
  doesn't. The LV term0 streams its 8 waves (send_step 50: every 50 rt
  cycles) to USB while a terminal is connected: the servoterm GUI's scope.
  0x80 = waves not linked in this config. cdc_tx is USB only: the
  smart-serial console (LinuxCNC, webui/mill on a machine) never gets it.
- Fix:     None needed in the drive. Raw USB readers drop 0xFF + 8-byte
  frames (servoterm-cli does; webui/mill's drive link does since
  2026-11-06; brdmot tools/bench/f2w_trace.py), or set term0.send_step = 0
  (the setup wizard does).
## 2026-11-05  Wizard: "the drive refused idm0.inertia = ..." in the mechanical step
- Area:    `servoterm-cli/setup/su_steps.c` (step_mechanical), `su_link.c` (su_link_set)
- Status:  Open
- Symptom: FANUC betaiS 4/4000 on the desk drive: the set of idm's starting
  inertia (3.1e-5) got no "OK idm0.inertia" within 2 s; idm0.min_pos and
  max_pos just before were accepted. The step went on from idm's default
  (2e-4) and measured j = 5.5e-4 in both runs, so no harm here; on a motor
  below 2e-4 the high start makes the gains too high (the reason the set
  exists).
- Cause:   Not known. Like the SEW run's "refused fault0.en = 0" (2026-10-29),
  an answer the link missed rather than a real refusal?
- Fix:     Open: retry the set once, or read the pin back, and abort the
  step if it isn't taken. (The second betaiS 4/4000, same step: taken.)

## 2026-11-05  fanuc_tw: RT_TOO_LONG with a motor config (decoding in the poll interrupt, then id_mot)
- Area:    `src/comps/fanuc_tw.c`, `shared/fanuc1p.c`
- Status:  Fixed
- Symptom: The setup wizard's first config (pid, pmsm, fanuc_tw_fb0) on the
  desk drive: HAL state RT_TOO_LONG, rt stopped, so hv0 sent nothing and
  the HV board stayed silent ("HV bus reads 0 V", looked like an HV
  firmware problem). With the encoder alone it had run (rt 3 us).
- Cause:   The TIM6 poll interrupt (8 kHz, above rt) decoded every frame:
  ~45 us each (byte-per-bit arrays, a bit-wise CRC, at -O1 from flash),
  ~1.6 polls per rt period, pushing rt (~140 us) past 200 us.
- Fix:     The interrupt only sends and copies the edge times; rt decodes
  the newest capture once per cycle, with a packed decoder (32-bit words,
  integer bit timing, table CRC). Bench: rt 157 us average / 170 max of 200
  (adc0 47 us is the biggest), interrupt 10 us; pins isr_us / isr_max_us.
  Test: host/tests/test_fanuc_tw.c checks the packed decoder equals the
  byte one on the recorded and 500 random frames; the timing itself has no
  host test (it needs the F4): check `hal` rt max with a motor config.
  Again with id_mot loaded (wizard, the second betaiS 4/4000): rt 198 us,
  stopped mid-measurement (the motor just stood). Cycle counts (DWT): edges
  to bits 2250 cycles, the outputs' mod() 840. Now: the edges become bits as
  toggle marks + a prefix XOR (1400 cycles), no mod(), -O3 for the decoder
  files, and the driver polls once per rt cycle from rt once the encoder
  answers (a cold one only wakes at ~8 kHz: TIM6 until 2000 good frames,
  and back to it after 40 bad polls). rt 140 us average. Tried and dropped:
  the turnaround from the TX DMA's complete interrupt (no busy wait) gave
  20 % sync errors, with any priority: the request must go out with
  interrupts off (something writes GPIOD meanwhile? not found).

## 2026-11-05  An HV board on v0.9.18-207 talks to master, only the version gate stops it
- Area:    `shared/common.h` (the F4/F3 packets), `src/comps/hv.c`
- Status:  Note
- Symptom: Desk drive 205735A45631 (HV board still v207) on master: fault 19
  HV_VERSION_ERROR, `version ... hv=0 hv_mismatch`, but `hv0.dc_volt` reads
  the bus (201.6 V): the link works.
- Cause:   Every protocol change since v207 is backward compatible: the new
  command flags (brake_on_loss, brake) are ignored by an old F3, the new
  state words (uid, fw_version) are just missing from its rotation, so it
  reports version 0. A v207 F3 lacks the F3 brake on F4 loss, the current
  offset drift tracking and the power-stage limits of the e-brake work.
- Fix:     `hv_update` (an old F3 bootloader may reject it at CRC_CHECK, see
  2026-10-29; then the DFU route), or `hv0.fw_check = 0` to run the old HV
  firmware knowingly. No old LV firmware is needed for an old HV board.

## 2026-11-05  fanuc_tw: driver for FANUC 2-wire pulsecoders (βiA128)
- Area:    `src/comps/fanuc_tw.c`, `shared/fanuc_tw.c`, `shared/fanuc1p.c` (f1p_frame), `conf/template/fanuc_tw_fb0.txt`
- Status:  Note
- Symptom: —
- Cause:   —
- Fix:     A new comp (not a change to `encf` or the `fanuci` probe) for the
  frame found on 2026-11-04: 24-bit position, turns, CRC-5 0x0B, state 3 /
  1 by frame bit 68 (not referenced), error after `max_err` bad polls.
  Debug pins for the unknown bits (words, changed bits, trace, a field by
  bit, alternate request codes). docs/fanuc_tw.md. Test:
  host/tests/test_fanuc_tw.c on recorded frames (incl. a CRC error and the
  not-referenced frame). Bench 2026-11-05, desk drive 205735A45631: state 3,
  ~200k frames, 0 CRC / sync errors, 1 µs rt. Names: comps can't have
  digits, hence `fanuc_tw` (two-wire).

## 2026-11-02  scopedump over the smart-serial console: watchdog reset
- Area:    `src/syscalls.c` (`_write`), `shared/sscon.c` (`sscon_out`)
- Status:  Fixed
- Symptom: hwtest suite (SEW drive, speed-ups on): "capture scope over
  smart-serial" got a bad scopedump; the drive reset mid-dump (errlog:
  "HANG: watchdog reset cmd scopedump nrt term0"), so "power field" and the
  end state failed after it.
- Cause:   `_write` waits in the main loop for room in the sscon tx ring
  (~1 kB/s), up to 100 ms a chunk, without feeding the watchdog. A scopedump
  is several kB: > 2 s in one command, and the 2 s IWDG (added after the
  last passing suite run, 10-28) reset the drive. Not the speed-ups.
- Fix:     The wait loop moved to `sscon_out` (shared), which calls
  `wdog_poll` while it waits; a chunk that timed out (link gone) drops the
  rest at once instead of 100 ms per chunk. Test: `host/tests/test_sscon.c`
  "sscon_out: feeds the watchdog while it waits", "a dead link waits one
  timeout"; on the bench the suite's "capture scope over smart-serial".

## 2026-10-29  Wizard over smart-serial: getf missed answers on the slow console
- Area:    `servoterm-cli/setup/su_link.c` (`su_link_get`)
- Status:  Fixed
- Symptom: Over the smart-serial console (~1 kB/s) steps failed with "no
  answer from the drive for fb_switch0.pos_fb" after a reset, though the
  drive answered every try (strace).
- Cause:   su_link_get stopped at the first newline: the previous answer's
  tail, with only the start of its own ("fb_switch0.pos_fb = -"). All
  three tries failed so. USB delivers an answer in one burst.
- Fix:     Read until the pin's own line is complete. Test: servoterm-cli
  `make check`, "get: the last answer's tail first..." (fails without).
  Also: the host simulator lacked `confcrc` (the config write's checks,
  every wizard sim case failed), and its brake followed `io0.out0` through
  a link the boot's relink had collapsed to fault0.mot_brake, so a console
  override of the output didn't reach it: `io0.out0_state` now (host/hw/io.c).

## 2026-10-29  SEW CMP40M: the KTY wiring couples PWM into the resolver
- Area:    bench wiring; HV board motor temperature input (`mtemp`, hv0.mot_temp)
- Status:  Workaround (KTY disconnected, mot_temp_type 0 for commissioning)
- Symptom: Wizard step 12 stopped with fault 2 (resolver amplitude < 0.15).
  Enabled at 0 A, no motion: res0.amp fell from 0.259 to ~0.20 and jumped
  0.16..0.25; the KTY read 46..62 degC on a cold motor. res0.phase 0.85 is
  already the best (swept disabled and enabled).
- Cause:   The KTY goes to the HV board, whose ground is the HV side's. Its
  wires run with the resolver's (SEW signal plug), so the inverter's
  common-mode swing reaches the resolver inputs. With the KTY unplugged,
  enabled at 0 A reads 0.259 +-0.001, the same as disabled.
- Fix:     For now none: the thermal model only. Options: run the KTY wires
  apart from the resolver's (or in the power cable), earth the HV supply's
  DC-, or read the KTY on the LV side. FB1 can't take a resolver as is (no
  excitation; 1 of 10 ADC samples), see the session of 2026-10-29.

## 2026-10-29  USB console stops sending, input still works (was: "F4 hung after enable")
- Area:    `lib/STM32_USB_Device_Library-1.2.0/Class/cdc/src/usbd_cdc_core.c`,
  `src/usb_cdc.c`, `servoterm-cli/setup/su_link.c`
- Status:  Open (the stall under current; the wizard reconnects, smart-serial
  avoids it). Fixed 2026-12-16: the wedge after a re-enumeration or bus reset
- Symptom: `/dev/ttyACM0` stays, the console sends nothing, the drive runs
  on and still takes input. Only under large motor currents: the wizard's
  id_mot (10000 rad/s^2) stalled it every run; 2400 queries over 27 min of
  soak motion (628 rad/s^2) never did.
- Cause:   (1) Fixed: ST's CDC went idle right after arming a ZLP (stuck
  after 350 port closes mid-output); transfers also never end on a full
  packet now. (2) Under current: a transfer stays armed (DIEPTSIZ 1 packet,
  0 bytes left, FIFO empty) and the host stops polling it; an abort, FIFO
  flush and resend don't revive it, a re-enumeration does. Interference on
  the USB link suspected (the Pi 4's xHCI and the bench's grounding).
- Fix:     The drive heals a lost DataIn, and aborts and resends a transfer
  the host polls (NAKs) but never gets. The wizard reopens its device when
  it goes away (by-id path, 15 s). A re-enumeration after "DTR set, no
  progress for 200 ms" was tried and removed: it also fired on plain flow
  control (a reader that paused 8 s, the host's tty full), looped (a bus
  reset left the CDC state busy, 45 in 10 min; usbd_cdc_Init clears it now)
  and left the console one packet behind (every soak answer one command
  late). From the drive's side a host that stopped polling looks like flow
  control. usbmon (/dev/usbmon1) saw EPIPE on the bulk IN during a soak.
  Tests: hwtest/suite `usb: 1000 port closes...`, servoterm-cli "reconnect:
  ..." (fails without). Tuning over USB came out lower (pos_bw 11.3 vs 35.4
  over smart-serial); the smart-serial config stays on the drive.
  2026-11-02, hwtest suite on the SEW drive (speed-ups on): stalled in
  "enable cycles" (cycle 2), every USB check after it failed. usbdiag over
  smart-serial: dtr 0, tx state 1, dieptsiz 1 packet / 9 bytes armed, the
  drive otherwise fine. A host-side re-enumeration (usb authorized 0/1)
  revived it for one command, then it stalled again at rest; a 24 V cycle
  recovered it and the rerun passed (5 enable cycles, motion, all USB).
  `usbdiag` puts the state in `errlog`. `tools/ssflash.sh` finds the drive
  by its by-id link (it came back as ttyACM1, ssburn failed on ttyACM0).
  2026-12-14, SGMAH 4 h soak (hw-20261214-131607, 300 mm/s, ordinary
  currents): stalled at 2.31 h (`hal` no answer), soak FAIL; 4 earlier soaks
  of 2.4-4 h never did. usbdiag over smart-serial: drive fine (up 2:25, fault
  0), dtr 0, tx state 1, dieptsiz 1 packet / 0 bytes armed, diepint 0x80 (no
  NAK, no ITTXFE: the host sent no IN tokens at all), 4.9 M bytes dropped.
  The Pi's kernel logged nothing. Reopening the port didn't help; a host-side
  re-enumeration (authorized 0/1) did, and held: 20 of 20 commands and a
  --dump after it, no drive reboot. So not only "under large current".
  2026-12-15/16: the root cause, on the drive. The next soak's first command
  got no answer, and nothing revived it: deconfigures, a real port reset
  (USBDEVFS_RESET), reopening. usbdiag (now with the core registers): IN
  endpoint enabled, not NAKing, one 64-byte packet armed, no global IN NAK,
  but FIFO 1 held 316 bytes (dtxfsts 0x31 of 0x80 words free). ST's driver
  leaves an armed IN transfer and its FIFO's packets through a deconfigure
  (USB_OTG_EPDeactivate only clears USBAEP) and a bus reset (only FIFO 0 is
  flushed); usbd_cdc_Init then armed the next transfer on top of them, and
  the core sent nothing again. My soak recovery (re-enumerate) could cause
  it: 12-15 the stall began right after test_reenum.py. Reproduced in 2
  rounds of hwtest/timing/usb_reenum.py (port closed 0 s, deconfigure).
- Fix (2026-12-16): cdc_in_abort() (NAK, disable if armed, flush FIFO 1)
  in usbd_cdc_Init and usbd_cdc_DeInit, shared with cdc_tx_heal's abort.
  Test: hwtest/timing/usb_reenum.py, 30 rounds of port closed 0/5/30 s then
  nothing / deconfigure / port reset: 30 of 30 answer at once (dead for good
  at round 2 before). The suite's usb checks pass (1000 port closes: healed
  35 once, right after those tests, then 0). A first command after a
  re-enumeration needs a leading newline: ModemManager probes the new
  device with AT...\r, a half line the next command is glued to (the soak
  console sends one on open). The original stall (12-14, after 2.3 h, no
  re-enumeration before it) is not explained by this: watch the next soaks
  with `usbdiag`'s core line.
  4 h soak hw-20261216-121759 on the fix (--usb-reenum-max 0): PASS, no stall.
  2026-12-21: heals during re-enumerations (brdmot #4; the suite's "healed
  35" on 12-16 was the count since boot, from usb_reenum.py before it): SOFs
  reach the CDC class while the host has deconfigured the device, and the
  heal took the transfer the deconfigure stopped for a lost DataIn and sent
  it again, and new transfers were armed on the closed endpoint (3-7 heals
  per 10 rounds). Fix: usbd_cdc_SOF does nothing but count unless
  configured. Test: usb_reenum.py now fails on any heal during its rounds
  (5 in 10 before, 0 in 30 after); the suite reports the port-close test's
  own heals. Under id_mot (brdmot #2): 5 wizard runs on the SGMAH at
  10000 rad/s^2, no stall, no reconnect, no heal (the 10-29 stall was the
  SEW bench, not tested again).

## 2026-10-29  Wizard: a lost deleteconf doubled the config; messages broke acks
- Area:    `servoterm-cli/setup/su_conf.c` (`su_conf_write`)
- Status:  Fixed
- Symptom: The flash config held its 21 lines twice (two hv comps, see
  below); later "no ack for line 18 (appendconf ...)" with the drive's fault
  messages in the answers.
- Cause:   Any output counted as the answer to `deleteconf` (which prints
  nothing), so a lost one appended to the old RAM text; the ack had to be
  the first line of the answer; "Fault 9: HV timeout error" in the
  flashsaveconf answer read as a failure; read-back kept message lines.
- Fix:     RAM size 0 checked after deleteconf (`confcrc`), acks searched
  in the answer, the RAM size checked before flashsaveconf, drive messages
  dropped from the read-back. Test: servoterm-cli `make check`, "conf write:
  ..." on a fake drive (fails 3 of 4 without the fix). Over smart-serial the
  read-back starts with a blank line ("verify failed: flash differs"):
  blank lines are ignored in the compare (same test, fails without).

## 2026-10-29  Doubled config in flash: a second hv comp kills the HV link
- Area:    `servoterm-cli/setup/su_conf.c` (`su_conf_write`), `src/config.c`
- Status:  Open (drive repaired; how the text got doubled is not known)
- Symptom: SEW commissioning, wizard step 12 onward: endless "Fault 9: HV
  timeout", the F3 sends nothing (hv0.crc_error 0, fw_version -1, dc_volt 0)
  across LV and 24 V power cycles. HV board LED: 1 blink per 1.2 s (F3 app
  running, fault 1 = no valid packet from the F4). The wizard's own
  `--dump`/`--load` fail in the fault flood.
- Cause:   The flash config held its 21 lines twice. Every `link pid` loads
  a full set of comps, so the drive ran `hv0` and `hv1` (and pid1, fault1, ...)
  on the one F3 UART; the F3 never sees a valid packet, and it only starts
  sending after one. Which write doubled it is open: `su_conf_write` takes
  any output as the answer to `deleteconf`, so a lost `deleteconf` appends to
  the old RAM text. Note `showconf` prints the flash text, not RAM
  (`confcrc` prints the RAM size).
- Fix:     Rewrote one copy (deleteconf, confcrc size 0, appendconf, size
  check, flashsaveconf, showconf compare), reset: link up, 202 V, no fault.
  Ideas: confirm `deleteconf` (RAM size 0) before appending; refuse a second
  instance of the hardware comps (hv, adc, io) in `load_comp`. No test yet.
## 2026-10-29  EBAZ4205: LinuxCNC didn't start, "Too many levels of symbolic links"
- Area:    the EBAZ4205 image (hostmot2 `ebaz4205/image`: ebaz-lcnc-modules), for millweb comps.py
- Status:  Fixed (image 2026.10.29.3; .1 and .2 withdrawn)
- Symptom: every loadrt failed: `hal_lib: dlopen: /usr/lib/linuxcnc/modules/hal_lib.so:
  ... Too many levels of symbolic links`, LinuxCNC ended at once.
- Cause:   the writable modules directory is a tmpfs of links to LinuxCNC's own
  modules, kept at a bind mount /run/ebaz/lcnc-modules-stock. `/` is a shared
  mount, so that bind was its peer: the tmpfs mounted over the modules directory
  propagated onto the stock copy too, and the links pointed at themselves. The
  chroot test of the image (halcompile only) couldn't see it.
- Fix:     `mount --make-private` on the stock bind; the script checks hal_lib.so
  resolves. Test on the board: hostmot2 `ebaz4205/tools/test-comps.sh`.

## 2026-10-28  EBAZ4205: LinuxCNC's NML gone after an SSH login as cnc ended
- Area:    the EBAZ4205 image (hostmot2 repo `ebaz4205/image`), seen in millweb
- Status:  Fixed (image 2026.10.28.3)
- Symptom: the console showed "millweb: Error buffer invalid" and "LinuxCNC
  status: emcStatusBuffer invalid", twice a second, for good; linuxcnc.log:
  "SHMEM: Can't take semaphore"; `ipcs -s` empty while LinuxCNC ran.
- Cause:   systemd-logind's default `RemoveIPC=yes`: about 10 s after the last
  login session of cnc ended (`UserStopDelaySec`), logind deleted every SysV
  semaphore and shared memory segment cnc owns, LinuxCNC's NML among them
  (millweb-supervisor runs LinuxCNC as cnc). Any SSH login as cnc did it.
- Fix:     `etc/systemd/logind.conf.d/ebaz.conf`: `RemoveIPC=no`; the image
  build refuses a rootfs without it. Test: hostmot2 `ebaz4205/tools/test-removeipc.sh`
  (on the board; 2026.10.28.2 fails it: 5 semaphores -> 0). Idea: millweb
  could say "LinuxCNC's connection is broken: restart it" once instead of
  repeating the two errors.

## 2026-10-26  The System card's buttons did nothing (system updates, first releases)
- Area:    `webui/mill/js/sysupdate.js`, `webui/mill/server/sysupdate.py`
- Status:  Fixed
- Symptom: On the EBAZ4205 images 2026.10.26.1/.2 the System card showed the
  version but Check, Upgrade and Restart did nothing; the page got no answer.
- Cause:   Three things. The card called `Live.sys` (the API is `Live.L`); a
  first fix used the global `LIVE`, which is still null when the hello arrives,
  so every page load threw (the whole live suite failed on it). And the
  replies merged the `{"t": "sys", ...}` snapshot into `{"t": "reply", ...}`,
  so the reply's type was overwritten and the page never matched it.
- Fix:     `Live.L.sys`; replies carry `status`/`check` only. Tests:
  `server/tests/test_sysupdate.py` (`test_replies_dont_carry_a_message_type`),
  `test/gui/live_suite.js` "system updates: ..." with
  `MILLWEB_UPDATE_CMD=test/fake-update-helper`.

## 2026-10-26  Live GUI suite on the EBAZ4205: some cases fail only in the full run
- Area:    `webui/mill/test/gui/live_suite.js` (remote, Chromium on a Pi 400 against the board)
- Status:  Open
- Symptom: In a full `make test-gui-live REMOTE=board:8080` run, "file page" (run
  with the cycle buttons, file management), "3D models" and "scope" failed; run
  alone (`-k`) the same cases pass, with and without the system-update change
  (the branch without it failed "3D models" alone once, too).
- Cause:   Not known; timing under load (a slow board and a software-rendering
  browser) is the likely one. Possibly the RemoveIPC fault above (2026-10-28):
  an SSH login as cnc during the run (stopping the harness) broke LinuxCNC's
  NML; re-run on 2026.10.28.3 or later before chasing the waits.
- Fix:     Open: find the waits that are too short in those cases.

## 2026-05-24  ARM firmware build hangs in add_version_info.py
- Area:    `tools/add_version_info.py`, `tools/crc32.py`, `tools/elf.py` (POSTLD step)
- Status:  Workaround (Debian 12's binutils 2.40 builds fine; 2.42 on Ubuntu 24.04 builds fine too since 2026-11-11)
- Symptom: `make` (and the bootloader/f3 sub-makes) hang after linking, in the
  CRC/version post-processing step. The python process spins at ~800 MB RSS and
  never finishes. The C compiles fine; only this post-link step hangs.
- Cause:   With modern binutils (2.42) the ELF places `.data`/`.bss` at their
  RAM LMA `0x20000000`, while flash sections start at `0x08000000`.
  `elf_to_bin()` walks sections in order and fills the gap between section LMAs
  with `0xFF`, producing a ~400 MB buffer; `CRC32.forge()`/`calc()` then iterate
  over it in pure python effectively forever.
- Fix:     Not fixed (we build the x86 host simulator only). Idea: in
  `elf_to_bin`/`add_version_info.py`, include only loadable flash sections
  (ALLOC+LOAD with LMA in the flash region) and skip RAM-LMA and debug sections,
  or cap/validate the computed image size before allocating.
- 2026-11-07: `make obj_app/stmbl.elf` (link + version patch + CRC) finished in
  seconds with binutils 2.42 / gcc 13.2.1 in the cloud container (`.data` LMA
  in flash, 0x0806884c). `make all` (bootloader, F3, .dfu) not tried there.

- 2026-11-11: the full `make deploy` (both bootloaders, F3, F4, f3/f4/stmbl .dfu) builds in ~5 s with Ubuntu
  24.04's gcc-arm-none-eabi 13.2.1 / binutils 2.42, three clean runs; no hang. The CI firmware job
  (.github/workflows/ci.yml) builds it on every push, so a return of the hang shows up there.

## 2026-05-24  ILP32 sscanf corruption in hal.c on 64-bit hosts
- Area:    `shared/hal.c` (`hal_parse_`, `hal_linked_pins`)
- Status:  Fixed
- Symptom: In the x86 host build every link command (`a0.x = b0.y`) silently
  failed with "not found: 0.<pin>" — the sink component name parsed as empty.
- Cause:   `sscanf("%li"/"%lu", &v)` where `v` was `int32_t`/`uint32_t`. The
  firmware targets ARM (ILP32, `long` == 32 bit) so this is correct on-device,
  but on an LP64 host `%l*` writes 8 bytes into a 4-byte stack slot and clobbers
  adjacent locals.
- Fix:     Widened the affected locals (`sinki`, `sourcei`) to `long` /
  `unsigned long`. No effect on the 32-bit ARM target; correct on LP64.

## 2026-05-24  common.h GCC version guard vs macOS Clang
- Area:    `shared/common.h`, `host/host_compat.h`
- Status:  Fixed
- Symptom: Host `make` failed with `#error gcc to old (< 5.0)` in `common.h`.
- Cause:   Apple `cc` is Clang, which defines `__GNUC__` 4 for GCC compatibility;
  the firmware guard is meant for the ARM cross-GCC toolchain, not the host.
- Fix:     `host_compat.h` defines `STMBL_HOST`; `common.h` skips the check when
  that macro is set.

## 2026-05-24  newlib-only M_SQRT3 missing under glibc
- Area:    `shared/comps/psi.c` (`dq.c`, `idq.c` for the V3 build)
- Status:  Workaround
- Symptom: Host build failed: `'M_SQRT3' undeclared`.
- Cause:   `M_SQRT3`/`M_SQRT1_3` are newlib `math.h` extensions; glibc does not
  define them.
- Fix:     Provided in `host/host_compat.h`, force-included by the host Makefile.

## 2026-05-24  printf %lu / uint32_t format mismatches on LP64
- Area:    `shared/hal.c` and others (diagnostic prints)
- Status:  Known
- Symptom: A few diagnostic prints (hal stats, pointers via `%x`) can show
  wrong numbers in the host build.
- Cause:   Firmware printf formats assume 32-bit `long` (ARM). On LP64 the
  widths mismatch. This is read-only (not memory-unsafe), unlike the sscanf bug.
- Fix:     Suppressed with `-Wno-format` in the host build. Could be made fully
  portable with `PRIu32` etc. if desired; cosmetic only for now.

## 2026-05-24  No aligned closed-loop motor example yet
- Area:    `shared/comps/motsim.c`, host test assets
- Status:  Fixed (2026-10-14)
- Symptom: There is no closed-loop motor test asset (command velocity, watch it
  track).
- Cause:   `motsim` needs a commutation angle (`com_pos` = electrical rotor
  angle) for aligned FOC; with `com_pos` fixed the open-loop current command
  does not spin the rotor cleanly. Wiring a commutation/encoder source is TODO.
- Fix:     TODO — add a commutation source (or drive `com_pos` from rotor angle)
  and ship a `examples/motor.servoterm` closed-loop asset.
  Done another way: `host/examples/drive_jog.txt` (run by `make test`) boots
  the real drive config on the simulated drive (`--drive`, `host/hw/`), with
  the encoder, fb_switch commutation and the F3 current loop. It jogs both
  ways closed-loop.

## 2026-05-24  Scope channels are 8-bit (lossy) by design
- Area:    `shared/comps/term.c`, `host/servoterm.c`
- Status:  Note
- Symptom: Scope CSV values are quantized.
- Cause:   The wire protocol encodes each channel as one byte
  (`(value+offset)*gain+128`, clamped 1..254).
- Fix:     For exact numeric assertions, query pins directly (e.g. `motsim0.vel`
  returns exact text). Use the scope CSV for waveform-shape checks.

## 2026-10-14  servoterm-cli: first command lost / garbage right after open
- Area:    `servoterm-cli/servoterm-cli.c` (real drive over /dev/ttyACM0)
- Status:  Fixed
- Symptom: A command sent immediately after opening the port got no reply,
  and stray bytes (e.g. `}`, 0x80) were printed as text.
- Cause:   The drive's `term` only reads commands once `cdc_is_connected()`
  sees the host connection, which lags the open. The scope stream (0xFF + 8
  bytes, nonstop while `send_step > 0`) also usually starts mid-frame, so
  channel bytes before the first 0xFF look like text.
- Fix:     Wait 0.3 s after open and discard everything read in that window
  before sending the first command.

## 2026-10-14  Command lines >= 64 bytes jam the drive's USB input
- Area:    `shared/comps/term.c` (`rx_buf[64]`), `shared/ringbuf.c` (`rb_getline`)
- Status:  Fixed (firmware; servoterm-cli keeps its limits for older firmware)
- Symptom: After sending a command line of 64+ bytes (including `\n`), the
  drive ignores that line and every line after it.
- Cause:   `rb_getline` only returns a line that fits in `len`. Otherwise it
  undoes the read (`rb_undo`) and returns 0, so the too-long line stays at the
  head of the ring buffer for good. `call_cmd()` also caps the command name
  and argument at 64 chars each, and its argument stops at the first
  non-printable char (`%[ -~]`), so a tab cuts an `appendconf` line short.
- Fix:     rb_getline looks for the '\n' without consuming, so a partial line
  stays in place (no rb_undo). A line with no '\n' in len bytes is dropped up
  to and including its '\n' (ringbuf.skip), and rb_getline returns -1; term
  prints "error: line too long, max 63 chars, dropped". The old loop also
  consumed one byte more than it rewound. Tested on the simulated drive's
  pty: 90- and 250-char lines are dropped with the error, the next lines
  work, a 63-char line still works. `call_cmd()`'s 64-char caps on name and
  argument are unchanged, so servoterm-cli's 52-char appendconf limit stays.

## 2026-10-14  Drive loses bytes when a command arrives split across USB packets
- Area:    `shared/ringbuf.c` (`rb_putc` vs `rb_getc`/`rb_undo`), `src/usb_cdc.c`
- Status:  Fixed (firmware, not yet run on hardware; servoterm-cli workaround kept)
- Symptom: During `servoterm-cli --load`, one `appendconf` line got no ack.
  Its `\n` was lost, so the next command (`showconf`) was glued onto it:
  the drive answered `adding ...# append to configshowconf`.
- Cause:   `usb_rx_buf` is written from the USB interrupt (`VCP_DataRx` ->
  `rb_putc`) and read in the main loop (`rb_getline`), with no locking. The
  tool sent the text and the `\n` in two writes, i.e. two USB packets.
  `rb_getline` read the partial line, saw no `\n` and rewound with `rb_undo`.
  If the interrupt adds the `\n` during that read-modify-write of `pos`/`len`,
  the byte is lost or lands in the wrong slot.
- Fix:     Tool side: servoterm-cli sends each command and its `\n` in one
  write of at most 64 bytes, i.e. one full-speed USB packet. It sends a lone
  `\n` at connect to end any stale half-line. It also checks each
  `adding <line>` ack exactly. With these changes, load/verify/restore passed.
  Firmware fix: disable the USB IRQ around `rb_getline`, or make `rb_undo`
  unnecessary by peeking for `\n` before consuming.
  Fixed 2026-10-14: rb_getline no longer rewinds (see the 64-byte entry),
  and both cdc_getline()s keep the writer out while reading: the F4 masks
  OTG_FS_IRQn, the F3 (whose rx_buf is filled from the rt interrupt, ls)
  disables interrupts for the copy. rb_getc in src/syscalls.c `_read` is
  still unguarded; nothing calls it.

## 2026-10-14  id_mot template links non-existent pins (offset not fed back)
- Area:    `conf/template/id_mot.txt`, `shared/comps/idm.c`, `shared/comps/pid.c`
- Status:  Fixed
- Symptom: `id_mot.txt` had `pid0.l = idm0.load`. Neither pin exists (pid's
  offset pin is `o`, idm's is `offset`), so the drive rejects it with
  "not found: pid0.l". With a constant load, `conf0.o` came out wrong.
- Cause:   With `pid0.o` unlinked, idm0.offset is learned open-loop. It
  integrates `fb_torque_cmd`, and pid's integral term holds the load, so the
  estimate grows linearly forever. The printed value just reflects run time
  multiplied by load. In the host sim (motsim, load -0.3 Nm, true o = +0.3),
  it rose steadily to 0.657 at 120 s, and inertia came out 0.000341 against
  a true 0.0002.
- Fix:     `pid0.o = idm0.offset`. In the same sim: offset converges toward
  0.3 (0.267 at the end of the run), inertia 0.000215, and pid's integral
  drops from 0.30 to 0.03. With no load, results are the same as before.
  Regression asset: `host/examples/idm_load.hal`. Not yet run on hardware.

## 2026-10-14  idm: damping and friction not separable at cruise speed
- Area:    `shared/comps/idm.c`, `conf/template/id_mot.txt`, `id_sys.txt`
- Status:  Fixed (host sim and hardware, 2026-10-14)
- Symptom: Host sim, no load: idm gave d = 0.00106 and f = 0.072 against a
  true 0.002 / 0.05. With high damping (d = 0.01, f = 0.01) all four
  estimates diverged: f +600..1700%, j collapsed to its clamp, and position
  error reached 2.4 rad.
- Cause:   (1) Most of the run is at one speed, where `d*v + f*sign(v)` is
  one number: the sum is right, the split is not. (2) The adaptive
  estimates feed pid's feedforward directly, so an error in one (f taking
  over d's share) feeds into the others, and tracking degrades.
- Fix:     idm now prints a least-squares fit instead of the adaptive
  estimates. The adaptive estimates still drive the feedforward during
  the run.
  - `vel_steps` (default 5) cycles the stroke speed in state 1.3.
  - `ls_fb` (default 1) fits against measured `vel_fb`/`acc_fb`, linked to
    vel1 in id_mot.txt. vel1 is model-free there because `vel1.torque = 0`.
  - `ls_lp` (20 Hz) filters torque, acc, vel and sign(vel) identically
    before the fit. Without it, the noise of the differentiated acc biased
    j by -97%.
  - id_sys reports `j_sys = fit - idm0.j_mot` (linked to conf0.j).
  - If the fit is unusable (< 1000 samples, singular, or j <= 0), idm prints
    a red warning and falls back to the adaptive values.
  Sim results, five plants, 4096-count encoder plus vel estimator: j +0..13%,
  d -4..+4%, f 0%, o 0%. id_sys: j_sys +1%.
  Regression asset: `host/examples/idm_load.hal`.
  Remaining: j reads high. In the simulated drive this is confirmed as
  current-loop lag, see "idm inertia reads high by a constant" below. Not
  tested with sensor noise.
  Hardware, 2026-10-14 (firmware v0.9.18-224-g89e4d95d, bench motor,
  id_mot, about 2 min, no faults): fit j = 0.000096, d = 0 (clamped, the raw
  fit was negative), f = 0.0946, o = 0.0265. Adaptive estimates from the
  same run: j 0.000066, d 0.00047, f 0.0884, o 0.0250. The two methods agree
  roughly. The earlier conf (old idm) had j 0.000207, o 0.064. Negative d
  probably means friction drops with speed (Stribeck effect), which
  f + d*v cannot model. Unverified: no independent measurement of j.
  That run still had the wrong encoder resolution (16384 instead of 10000,
  see "Bench motor: encoder resolution misconfigured"). Rerun after the fix:
  j = 0.000044, f = 0.038, o = 0.0001; d = 0.0001 is from a separate speed
  sweep (20-157 rad/s), not from idm. These values are in
  `hwtest/burnin/ECMA-C30604FS/stmbl.conf`.

## 2026-10-14  autotune smaller issues (idpmsm, ids)
- Area:    `shared/comps/idpmsm.c`, `shared/comps/ids.c`
- Status:  Note
- Symptom/Cause:
  - FIXED idpmsm state 1.3 (L): resets `tmp0/tmp1` but not `tmp2/tmp3`. So
    on a second run in the same boot, the "low" averages start from the
    previous run's values.
  - FIXED idpmsm state 2.3 (mot_fb_offset): low-pass filters `-pos_fb`
    without handling angle wrap (now a sin/cos average; the noiseless sim
    can't show the flicker across +-pi, only that results don't change). If the locked rotor sits near ±pi, the average mixes
    +pi and -pi and the offset comes out wrong.
  - FIXED (now en_out) idpmsm state 2.3 writes `PIN(en) = 0`, but `en` is linked to
    `fault0.en_out` and gets overwritten next cycle, so it has no effect.
  - FIXED ids state 0 resets `step = 0.1`, `rep = 1` every time, so nrt_init's
    0.25 / 2 never apply. `rep` is not used anywhere.
  - idm: `inertia_sum/damping_sum/friction_sum/offset_sum` are computed but
    never used or printed. Only the adaptive estimates are reported.
- Fix:     2026-10-14: all but the idm sums fixed, see the FIXED items and
  their commits. ids: nrt_init now sets the step that runs (0.1) and
  state 0 no longer overwrites it, so `ids0.step` can be set. The idm sums
  stay: they are readable pins and cost nothing.

## 2026-10-14  Firmware build: duplicate shared/crc.c after the sys_id merge
- Area:    `Makefile` (SOURCES), merge `03a901d6`
- Status:  Fixed
- Symptom: `make` failed at link: `multiple definition of calc_crc8_table`
  and `calc_crc8`.
- Cause:   Both branches added `SOURCES += shared/crc.c`, and the merge kept
  both lines, so `crc.o` was linked twice.
- Fix:     Removed the duplicate line. Separately, the add_version_info.py
  hang (2026-05-24 entry) did not happen on the bench Pi (Debian 12,
  aarch64, gcc-arm-none-eabi 12.2.1, binutils 2.40, newlib 3.3.0). There,
  `.data` gets its flash LMA from the program headers, so `elf_to_bin`
  has no 0x08000000 -> 0x20000000 gap. Full `make all` takes about 30 s on
  4 cores. The hang seen with binutils 2.42 is still unexplained.

## 2026-10-14  Config/template lines >= 64 chars silently end hal_parse
- Area:    `shared/hal.c` (`findline`), `shared/config.c` (`link`), `src/config.c` (`loadconf`)
- Status:  Fixed (templates); Known (firmware limit)
- Symptom: On the drive, `link id_mot` applied only the first part of the
  template. `idm0.vel_fb`/`acc_fb` stayed unlinked, and `vel1.torque = 0`
  and `conf0.max_pos_error = 0` never applied. There was no error message.
- Cause:   `findline()` looks at most 64 chars ahead for `\n` and returns 0
  otherwise, which ends `hal_parse()`'s loop. A 72-char comment line added
  to id_mot.txt cut the template there. This affects templates (`link`)
  and the flash config at boot (`loadconf`). The host sim did not catch
  it: the test scripts had the template lines inlined, and the host build
  does not include `config.c`.
- Fix:     Shortened the comments. `tools/create_config.py` now fails the
  build on any template line over 63 chars. servoterm-cli `--load` already
  limits config lines to 52. Firmware idea: have findline() skip to the
  real `\n` instead of giving up after 64 chars.

## 2026-10-14  ids (id_pid) never tunes vel_bw: first cycle cost starts at min_cost
- Area:    `shared/comps/ids.c` (state 0 / 1.2)
- Status:  Fixed (sim and hardware)
- Symptom: On the bench motor, id_pid finished in ~25 s with
  `vel_bw = 70.000000`, exactly 0.7 (kd) times its starting value of 100.
- Cause:   State 0 set `cost = min_cost` instead of 0. The first cycle's cost
  is then min_cost_init plus the real cost, and min_cost stays
  min_cost_init. Whenever the real cost exceeds 0.2 * min_cost_init, the
  check `cost > min_cost * kt` fires on the first evaluation, so vel_bw is
  multiplied by kd and the search moves on without tuning it. In the host
  sim the first cycle is cheap, so it does not trigger (vel_bw 124 before
  and after the fix).
- Fix:     Start cost at 0. Rerun on the bench motor on 2026-10-14 with the
  fixed firmware, after the encoder-resolution fix: id_pid now tunes vel_bw,
  ending at pos_bw 42.8, vel_bw 500 and vel_d 1. The last two are marked
  "(cap)" in `hwtest/burnin/ECMA-C30604FS/stmbl.conf`: they are limits, not
  tuned optima.

## 2026-10-14  Bench motor: encoder resolution misconfigured (16384 vs 10000)
- Area:    drive config (`conf0.mot_fb_res`, `conf0.polecount`), `src/comps/enc_fb.c`
- Status:  Fixed (config)
- Symptom: Clicks / torque catches every 0.607 "rev". The + direction
  needed 2-5x the current of the - direction, with the voltage vector
  rotated up to ~68 deg off the q axis. A POS_ERROR fault at +157 rad/s.
  id_pmsm reported 8 pole pairs.
- Cause:   The motor has a 2500-line encoder (10000 counts/rev), but the
  config used the default 16384. `enc_fb` wraps the counter at `res` and
  re-zeroes `abs_pos` at each index pulse. With the wrong res, the
  commutation angle drifts ~42 deg electrical per revolution and jumps at
  every index pulse, once per real rev = 10000/16384 = 0.610 measured rev.
  The pole pairs read 5 * 16384/10000 = 8.2, rounded to 8.
  `enc_fb0.indexprint = 1` showed the counter at successive index pulses
  stepping by 10000 mod 16384.
- Fix:     `conf0.mot_fb_res = 10000`, `conf0.polecount = 5`, then reran
  id_pmsm (offset -0.631) and id_mot. Speed sweep +-20..157 rad/s is
  symmetric: torque 0.03-0.05 Nm in both directions, before up to 0.43 Nm
  in +. Hint: if id_pmsm's pole pairs are not a plausible integer for the
  motor, or catches repeat at a non-integer fraction of a rev, check
  mot_fb_res against the encoder datasheet.

## 2026-10-14  vel_int keeps an extrapolated overshoot when a move stops
- Area:    `shared/comps/vel_int.c` (sserial template: `vel_int0`)
- Status:  Fixed (simulated drive; not seen on hardware)
- Symptom: After a move stops, the drive holds a position offset from
  LinuxCNC's `pos_cmd`: 15 mrad (0.024 mm) after a 19.7 rad/s jog in
  `host/examples/drive_jog.txt`; LinuxCNC on the sim shows ~0.016 mm ferror
  after each G0. `pid0.pos_error` itself is ~0.
- Cause:   `vel_int` extrapolates `pos_in` by `vel_in` between updates and
  only resets to `pos_in` when it changes (`EDGE(p)`). If the last update of a
  move has vel != 0 and the next one repeats the same position with vel = 0,
  the extrapolation over that 1 ms (minus the 0.2 ms first cycle) stays.
- Fix:     A new command is now a change of pos_in or vel_in (the raw vel_in,
  before the watchdog zeroes it), kept per instance in the ctx. EDGE() kept
  its last value in a function-level static, shared by all vel_int
  instances. drive_jog.txt: standstill offset 0.024 mm -> 0.001 mm (one
  encoder count). The watchdog still stops extrapolating after wd.
  Bench, 2026-10-14, LinuxCNC + hm2 + the second drive, 8 moves up to
  500 mm/s: linrev0.cmd_out - vel_int0.pos_out at rest is 0 with v243 and
  also with v225 (old code). LinuxCNC ramps vel_cmd to ~0 before the last
  packet, so the stop-from-speed case only came from the sim's `lcnc`
  command. Rest ferror 0.000..0.003 mm with both.

## 2026-10-14  Simulated drive: what differs from the real one
- Area:    `host/hw/*.c`, `host/drive.c`, `host/lcnc/`
- Status:  Note
- Symptom: n/a. The sim runs the drive's own config and control comps, but:
  hv (F3) is modelled as curpid at 20 kHz (current and voltage mode) + a PMSM at 80 kHz, without PWM
  delay or dead time; current noise (`hv0.sim_cur_noise`) and the F3 packet
  delay (`hv0.sim_fb_delay`) are optional, off by default; the encoder is ideal
  (exact counts, index); no hv/thermal faults; `hv0.dc_cur` doesn't exist on
  the real hv either, so it is left out. `pe`/`velbuf`/`res` links fail the
  same way as on the drive ("not found").
- Cause:   by design.
- Fix:     n/a. Two gotchas from building it: the drive's HAL symbols
  (`hal_init`, ...) clash with LinuxCNC's, so `host/lcnc/Makefile` makes all
  but the `stmbl_sim_*` API local with objcopy; and the sim's printf buffer
  must hold a whole `showconf` (15 kB), or `servoterm-cli --dump` is cut off.

## 2026-10-14  linuxcnc started without a tty: output only in /tmp, deleted on success
- Area:    `/usr/bin/linuxcnc` (LinuxCNC 2.9.1), headless tests
- Status:  Known
- Symptom: `linuxcnc stmbl.ini > log` from a script leaves an empty log. With
  `$DISPLAY` set, a failed start pops the error-report dialog on the desktop.
- Cause:   Without a tty the script redirects to `/tmp/linuxcnc.{print,debug}.*`
  and only copies them to `~/linuxcnc_{print,debug}.txt` on failure. The
  DISPLAY program is started as `<DISPLAY> -ini <file>`.
- Fix:     For headless tests: `env -u DISPLAY linuxcnc ...`, a display program
  that ignores its arguments and writes its own result file.

## 2026-10-14  idm inertia reads high by a constant: current-loop lag
- Area:    `shared/comps/idm.c` (least-squares fit), `conf0.cur_bw`
- Status:  Fixed (simulated drive and bench)
- Symptom: `link id_mot` on the simulated ECMA motor (tuned config,
  `cur_bw` 1000) reports j = true + ~0.000045 kg*m^2 at any true j
  (0.00003 -> 0.000075, 0.0003 -> 0.000349). f, d and o come out right.
  The bench motor measured 0.000044 against a 0.000030 datasheet value.
- Cause:   The fit relates the commanded torque (`pid0.torque_cmd`) to the
  measured acceleration, but the real torque lags it (current loop
  bandwidth, one rt cycle to the F3). With `cur_bw` 4000 the error drops to
  +0.000013.
- Fix:     pmsm_ttc has `cur_fb` (linked to `hv0.iq_fb` in pmsm.txt) and
  `torque_fb` = cur_fb * 1.5 * polecount * psi. id_mot.txt links
  `idm0.torque_fb` to it; when that pin is linked, the fit uses it instead of
  the command (DC motors keep the command). Simulated drive, cur_bw 1000:
  j 0.00003 -> 0.000033, 0.000044 -> 0.000047, 0.0001 -> 0.000104,
  0.0003 -> 0.000303; d, f, o unchanged. Regression: drive_id_mot.txt.
  On hardware hv0.iq_fb is about one rt cycle older than in the sim (the F3
  packet), which may bias j slightly low; check on the bench.
  Bench, second drive (v243): j 0.000020 and 0.000027 at max_acc 250,
  0.000030 at 5000 (datasheet 0.000030). See the max_acc entry.

## 2026-10-14  Build warnings in our own code
- Area:    `src/comps/hv.c`, `stm32f303/src/comps/ls.c`, `f3_boot/src/main.c`,
  `shared/hal.c`, `shared/crc.c`, `shared/angle.c`, `src/comps/smartabs.c`,
  `src/comps/encs.c`
- Status:  Fixed
- Symptom: Firmware `make all` gave 32 warnings, host 5; none was a real bug.
- Cause:   Mostly GCC 12 object-size checks: the stmbl_talk CRC was given
  `&header.slave_addr` (1 byte) and reads whole words from there. Also
  `comp_by_name(NAME)` with string literals, non-const CRC8 args, an unused
  `volatile foo`, float math in `modi()`, pointer-to-int casts on LP64.
- Fix:     CRC start is now `(uint32_t *)&packet + 1` (the same address, since
  the 4-byte crc is the first field); `comp_by_name(const char *)`;
  `calc_crc8(const ...)`; `(void)CCR3` read; `modi()` is `v % m`; casts go
  through `uintptr_t`. Machine code is unchanged except `modi` (integer
  only now) and encs (the stack slot for foo is gone; the register read
  stays). Now 0 own warnings in all three builds. The 7 left are in `lib/`
  (CMSIS `sp` clobber, USB `packed` attribute, F3 HAL `CLEAR_BIT` on IDR)
  and are left alone.

## 2026-10-14  rb_read leaves pos at bufsize after a read to the end
- Area:    `shared/ringbuf.c` (`rb_read`)
- Status:  Fixed
- Symptom: none seen; found while reworking rb_getline.
- Cause:   `if(pos > bufsize)` instead of `>=`: a read that ends exactly at the
  end of the buffer leaves pos = bufsize. rb_read itself copes on the next
  call, but rb_getc then reads buf[bufsize], one byte past the buffer.
- Fix:     `>=`.

## 2026-10-14  idpmsm prints mot_fb_offset with the wrong sign when mot_fb_rev = 1
- Area:    `shared/comps/idpmsm.c` (state 2.5 print), `shared/comps/fb_switch.c`
- Status:  Fixed (simulated drive; not yet run on hardware)
- Symptom: Simulated drive, tuned bench config (mot_fb_rev = 1), id_pmsm at
  several encoder index positions, then the printed offset put in the
  config: commutation error -0.05, -0.44, +0.40, -2.44, -1.17 rad electrical
  depending on the index. The bench motor's -0.6308 happens to be about
  -pi/5, where the sign doesn't matter (offset = -offset mod 2pi/5).
- Cause:   idpmsm commutes with (pos_fb + offset) * pp, where pos_fb
  (fb_switch0.mot_abs_fb_no_offset) is already reversed. fb_switch reverses
  mot_fb_offset together with the position: (pos_fb - offset) * pp.
- Fix:     idpmsm gets `fb_rev` (id_pmsm.txt: conf0.mot_fb_rev) and prints the
  offset negated when it is set. Error is now 0.021 rad at every index
  position (the lock is held off by friction). Re-run id_pmsm on any motor
  with mot_fb_rev = 1 whose offset is not near a multiple of pi/polecount.

## 2026-10-14  idpmsm L reads about 4x high
- Area:    `shared/comps/idpmsm.c` (state 1.3)
- Status:  Fixed (simulated drive and bench motor)
- Symptom: Simulated drive, true L 0.023 H: id_pmsm printed l = 0.091. The
  bench motor read 0.023 against a 6.71 mH datasheet value (3.4x).
- Cause:   ud toggled every rt cycle, and L came from the mean currents of
  the two halves: L = dU / dI * period. That assumes the current is sampled
  exactly at the ripple's peaks, and even then dI is the peak-to-peak
  ripple, U*T/(2L), so the result is at least 2L. The sim samples 3/4 into
  the cycle, which halves the measured swing again: 4L. The real F3's
  sample timing gave 3.4x.
- Fix:     Square wave with `l_half` (8) rt cycles per half. From each pair of
  samples at the same voltage, l * di = period * (u - r * i_mean), so
  l = (u_hi - u_lo - r * (i_hi - i_lo)) / (slope_hi - slope_lo), with the
  voltage per sample taken from ud_fb (it comes with id_fb) and pairs near
  a switch skipped. Sample timing and feedback delay don't change slopes.
  Simulated drive, L 0.1 mH..100 mH (L/R 0.4..20 ms), 0..2 cycles delay,
  up to +-0.1 A noise: within 1.5% (0.2% for the bench motor). Full
  id_pmsm with delay and noise: `host/examples/drive_id_pmsm.txt`.
  Bench motor, 2026-10-14, firmware v0.9.18-243-g128b9b92: l = 0.00489
  (config had 0.0230 from the old method: 4.7x, as the sim predicts);
  r 2.337, polecount 5, offset equivalent to the config's, psi 0.04916.
  0.00489 lies between the datasheet's 6.71 mH and half of it, so the
  datasheet doesn't settle which it quotes. Second drive, same motor:
  l = 0.004911 (+0.5%), r 2.304, polecount 5, offset equivalent, psi 0.04979. The bench config has
  conf0.l = 0.023, so its current loop (kp = cur_bw * l) runs about 3x
  faster than cur_bw says; after re-measuring, raise cur_bw if needed.

## 2026-10-14  idm: bench motor's inertia barely observable at max_acc 250
- Area:    `shared/comps/idm.c` (`max_acc` default 250 rad/s^2)
- Status:  Open
- Symptom: Bench motor (datasheet j 0.000030 with brake), fit against
  measured torque. First drive: j 0.000008 and 0.000010 at the default
  max_acc 250; 0.000022 at 2000; 0.000027 at 5000 (but its DC-bus reading
  went wrong around then, which scales the F3's output). Second, healthy
  drive: 0.000020 and 0.000027 at 250; 0.000030 at 5000. f 0.032..0.042.
  The simulated motor gives 0.000033 at 250.
- Cause:   At 250 rad/s^2 this motor needs j*acc = 0.0075 Nm, against
  0.04 Nm friction and +-0.03 Nm sample-to-sample current scatter, so the
  fit is dominated by what f + d*v doesn't model (bearing catches, cogging,
  friction falling with speed: d comes out negative). The sim motor has
  none of that.
- Fix:     Idea: choose max_acc so that j*acc is several times f (e.g. from a
  first pass, or a larger default), and/or print the fit's residual so an
  unreliable j shows. 5000 was fine on the bench motor (no faults).

## 2026-10-14  USB text and scope frames mix when the drive's TX buffer overflows
- Area:    `src/syscalls.c` (`_write`), `src/usb_cdc.c` (`cdc_tx`), USB VCP, shared/cdc_in.h
- Status:  Fixed (unit test + source check); bench check open
- Symptom: Scope bytes inside text: `[..] ?zy?L?{??conf0.j = ...` while
  logging 9-byte frames at 5 kHz (most frames were lost too), and 2 of 141
  `servoterm-cli --dump` reads with 9 text bytes missing or 1 replaced.
- Cause:   (confirmed 2026-11-11) `_write` and `cdc_tx` wrote into APP_Rx_Buffer
  without checking the free space: the write pointer lapped bytes the USB
  interrupt hadn't sent yet when the host didn't keep up. Both run in the
  main loop (one writer), so it was only the missing check.
- Fix:     2026-11-11: both through `cdc_in_put` (shared/cdc_in.h): a scope
  frame goes whole or not at all, text as much as fits; `_write` waits up to
  20 ms in the main loop (feeding the watchdog) for the host, then drops.
  `usbdiag` shows `dropped`. Tests: host/tests/test_cdc_in.c (a simulated
  USB interrupt draining slower than the writers; the old code overwrote
  unsent bytes and split frames), host/tests/check_usb.py. Bench: scope at
  5 kHz while dumping the config: no text garbled, `dropped` counts the loss.

## 2026-10-18  setsserial could not flash through the smart-serial loader
- Area:    `shared/lbp_dev.c`, `bootloader/src/main.c` (sserial_loader),
  `servoterm-cli` (--update exit code); 7c81 card, SSLBP v43
- Status:  Fixed (bench)
- Symptom: (1) hostmot2 at 115200 found no remote: "found a" with a blank
  name, setsserial "Unable to find sserial remote". (2) Then every write of
  setsserial failed ("Error in sslbp_write_long/_byte/_double", "Error flag
  set after CMD Clear 1"), thousands of times, while the data still landed.
  (3) The erase-size read was dropped. (4) `servoterm-cli --update` exited 1
  after a good update.
- Cause:   (1) In setup mode (115200) hostmot2 keeps a remote only if the
  second byte of its card name is 'I'; the loader was "stbl". (2) SSLBP
  (source in Mesa's 7c81 package, hostmot2/source/sslbp.zip) waits for one
  reply byte to every write, the CRC of no data (0x00); the loader sent
  none to memory writes. (3) The loader dropped a partial request after
  1 ms of silence. (4) After applying, servoterm-cli read the port while
  the drive reset. The branch's host model had none of these: it followed
  hostmot2's C code, not the card's firmware. Found by running the
  loader's lbp_dev inside the application at 115200 with a byte log.
- Fix:     Name "sIbl" (HAL name ...sibl.0.0); a 0x00 reply to every write;
  local-write CRCs checked; 20 ms idle; no erase inside a commit (stale
  data fails it, erased afterwards); `make ssfw_install`; servoterm-cli
  skips the trailing read after applying. Bench: setsserial 23 blocks in
  67 s without errors after hardboot. Tests: test_bootloader (name rule,
  write replies, bad-CRC local write), hwtest/suite update_usb, setsserial.
  Also: inc/commandslist.h now depends on the Makefile (a removed source
  left a stale command list and a link error).

## 2026-10-17  DFU entry unreliable; stmbl bootloader's DFU path dead; hardboot locked up
- Area:    `src/main.c` (`bootloader`, `dfu_request_check`), `bootloader/src/main.c`,
  `src/config.c` (`hardboot`), `tools/bootloader.py`, `base.mak` (`btburn`)
- Status:  Fixed
- Symptom: (1) `bootloader` rebooted into the app instead of DFU in 10 of 20
  round trips (every other one). (2) With a bad app CRC, or the bootloader's
  magic word, the drive came up with no USB at all; an interrupted flash plus
  a power cycle needed BOOT0. (3) `hardboot` left USB enumerated and the
  console dead until a power cycle. (4) `btburn` waited a fixed 1 s for DFU.
- Cause:   (1) The app jumped into ST's ROM from the running firmware; after
  dfu-util's `:leave` (a jump into flash, no reset) the ROM went straight
  back to flash. (2) The stmbl bootloader jumped into the ROM without
  mapping the system memory at 0 (AN2606), so the ROM's USB interrupts used
  our vector table. (3) hardboot erases sector 4, which holds the vector
  table, with interrupts on: the next one jumped into blank flash. (4) And
  ST's ROM itself still goes back to flash in about 1 of 20 entries even
  from a clean reset (a counter shows the bootloader did take the request),
  most likely on a USB reset while the host enumerates it.
- Fix:     `bootloader` leaves a request word in CCM (0x1000FE00) and resets;
  the bootloader (v0.9.18-289+) takes it straight from reset, an older one
  passes it on to the app's SystemInit(), which jumps before any clock
  setup. The bootloader remaps system memory and counts requests (`about`).
  hardboot keeps interrupts off from the erase to the reset. bootloader.py
  waits for 0483:df11 and resends up to 10 times (first poll after 1.5 s;
  polling at once raised ROM bounces from ~2 to ~7 in 25); btburn waits for
  the device instead of a fixed sleep. Bench: 50/50 end-to-end entries, 3/3
  hardboot recoveries without BOOT0. Tests: hwtest/suite "bootloader: …"
  and "hardboot: …" (hw).

## 2026-10-17  USB console crawls after a smart-serial console session
- Area:    `shared/sscon.c` (`sscon_reset`), `src/syscalls.c` (`sscon_out`)
- Status:  Fixed
- Symptom: The 1 h soak, started right after a hwtest/suite run, failed in
  seconds: `hal` answers trickled in for seconds and ran into the next
  commands (console_no_answer, garbled HAL state). A config dump took 7 s
  instead of 2 and came back short.
- Cause:   `sscon0.active` was set by the first console byte from LinuxCNC
  and never cleared; a link timeout (LinuxCNC stopped) kept it. Every print
  then went into the 2 KB smart-serial ring, which nothing drained, and
  waited 100 ms per 8-byte chunk for room: ~80 bytes/s on USB too, until a
  reset. (64-byte chunks would have made it ~640 bytes/s.)
- Fix:     sscon_reset clears `active` and drops unsent output; it becomes
  active again when LinuxCNC sends. test_sscon covers it; hwtest/suite's
  post phase checks the USB console's speed after LinuxCNC exits.

## 2026-10-17  Autophasing kicked up to 1 mm, and failed silently against a stop
- Area:    `shared/comps/fb_switch.c` (autophasing), `shared/comps/fault.c`,
  real drive with the ECMA-C30604FS (2500-line incremental, no U/V/W)
- Status:  Fixed (sim and bench); a blocked rotor on the bench not yet tried
- Symptom: (1) Some boots: LinuxCNC machine on -> "joint 0 following error":
  pos_fb swung up to 0.9 mm within ~60 ms of each enable (two drives) until
  the encoder index was passed. (2) Against a mechanical stop, phasing
  "succeeded" with a wrong angle; once free the axis could not move or ran
  away (user's experience; reproduced in the sim: 172 deg off, fault 5).
- Cause:   The align method lets the rotor fall into a d current at an
  angle guessed from the boot's encoder zero: it moves up to half an
  electrical period (1 mm here), depending on where it sat at boot; if it
  cannot move, the guess stays. A faster correction (phase_gain 1000) ran
  away 39..45 mm on the bench.
- Fix:     Probe phasing (phase_mode 1, default; 0 = align, 2 = none for
  id_pmsm / rlpsij): 16 short current pulses round the circle, the
  movement each causes correlated with its angle (one side blocked only
  halves it); pulses grow until the rotor moves; the field turns between
  pulses instead of jumping (vel2 + cur_ind turned jumps into a wrong-way
  q current); the rotor's own movement stays in the feedback, the
  command's is absorbed. A check (+q / -q pulses) after either method:
  wrong way or no movement -> fault PHASING_ERROR (17), phase_fail says
  why. Sim: swing 0.03..0.06 mm (align 0.18..1.06), ~4 deg; stop on either
  side phases, blocked both ways faults. Bench: swing 0.11..0.19 mm (align
  0.47..1.12), LinuxCNC suite 15/15 (re-enable 0.11 mm). LinuxCNC side
  still allows PHASING_FERROR until homed (phasing_ferror.hal). Tests:
  host/tests/drive_phasing_*.test, console_link (jog while phasing).

## 2026-10-17  flashsaveconf stalls rt: RT_TOO_LONG after a config save
- Area:    `src/config.c` (`flashsaveconf`, `hardboot`)
- Status:  Fixed
- Symptom: `servoterm-cli --load` (which ends with flashsaveconf) or a bare
  flashsaveconf left the drive in HAL state RT_TOO_LONG, rt and frt stopped,
  until reset. Bench: 4 of 5 saves of the unchanged config, rt max ~122 us.
  This was the first drive's "three boots ended in RT_TOO_LONG" (2026-10-14).
- Cause:   The 16 KB sector erase stalls every flash fetch, interrupts
  included, for 0.25 s or more; afterwards the rt ISR finds its DMA flag set
  again and stops the HAL. Nothing stopped rt around the erase.
- Fix:     flashsaveconf refuses while fault0.en_out is set, stops rt/frt for
  the erase and write and starts them again (as `start`); hardboot stops the
  HAL first. Bench: 8 of 8 saves kept HAL_OK2, config unchanged. Test:
  hwtest/suite "flashsaveconf x3" and "--load" (hw; the sim has no stall).

## 2026-10-14  HV board reads the DC bus low (and RT_TOO_LONG stops)
- Area:    HV board DC sense (`hw/kicad/v4.0/hv_sense.sch`: R77, R78 249k,
  R79 3.9k into the F3 ADC; `stm32f303/src/comps/io.c` udc, fixed 3.3 V ref),
  `src/main.c` rt ISR overrun check
- Status:  Open (hardware suspected)
- Symptom: Bench, 2026-10-14 from about 19:30: the supply stayed at 300 V
  (user), but hv0.dc_volt fell from 296.9 to ~145 V and then wandered
  148..179 V with the drive disabled. Supply set to 200 V, meter at the
  drive's connector steady 200 V: hv0.dc_volt 137.5..139.2 V as a sawtooth
  (sinks ~1.5 V over 10..15 s, jumps back). Same readings with firmware
  v243, v248 (console changes reverted) and v225, so not firmware.
  pwm_volt follows the low reading, so the F3 outputs ~1.45x the commanded
  voltage. The RT_TOO_LONG stops in the same window were not boots: the
  drive was never reset, and `--load` writes to flash stalled rt (see
  "flashsaveconf stalls rt" below). Unrelated to this fault.
- Cause:   The input feeds the DC link directly (no precharge element), so
  the measurement is wrong: the ADC sees ~1.08 V instead of 1.55 V at 200 V.
  A high-side resistor (R77/R78) gone high, leakage across R79, or the F3's
  3.3 V analog supply off. Not measured yet.
- Fix:     Measure across R79 against GNDPWR (expect 200 V * 3.9k / 501.9k =
  1.55 V) and the F3's 3.3VP. No motor tests until the reading is right;
  bench results from before 19:30 (id_pmsm, first id_mot runs) were taken
  while it still read 296.9 V.

## 2026-10-14  Drive rebooted during id_mot and then hung (once)
- Area:    second bench drive, firmware v0.9.18-243-g128b9b92
- Status:  Open (cause not reproduced); the hang part is fixed
- Symptom: 30 s into id_mot (max_acc 250, state 1.3) the drive dropped off
  USB and re-enumerated (an F4 restart), then enumerated but answered
  nothing on the console until the user power-cycled it. LEDs normal after.
  The same run then passed 3 times (2 with a scope log, 1 polled), and
  id_mot / id_pmsm / LinuxCNC moves all ran without it again.
- Cause:   The hang fits a fault in the main loop: all fault handlers
  (`src/stm32f4xx_it.c`) called hal_error() and returned into the faulting
  instruction, which faulted again forever, while the USB IRQ (priority 15)
  kept the drive enumerated. No watchdog either (HAL_WATCHDOG is off). No
  firmware path resets the chip on its own, so the restart before it is
  still unexplained; a logic-supply dip or EMI reset is most likely.
- Fix:     Fault handlers now save a record in CCM RAM (fault, stacked PC/LR,
  CFSR/HFSR/BFAR, active HAL functions) and reset; `crash` prints it until
  power-off. After 3 crashes without 10 s of running, the drive boots in safe
  mode (no config, no drive components, console working); the next `reset`
  boots normally. Bench, with the `fault` command (now a real bus fault: it
  wrote to locked flash, which only set a flash error flag): the record
  showed BusFault at 0x30000000 with the PC in fault(); 3 quick faults gave
  safe mode, then `reset` a normal boot, config unchanged. Tests:
  hwtest/suite "faults: …" (hw only). If it recurs: run `crash` before
  power-cycling.

## 2026-10-14  stmbl_sim returned the previous packet's answer (1 ms extra lag)
- Area:    `host/lcnc/sim_api.c` (`stmbl_sim_update`), `host/lcnc/stmbl_sim.c`
- Status:  Fixed
- Symptom: LinuxCNC on the simulated drive: following error 0.84..1.0 mm at
  500 mm/s (LinuxCNC's own 1 mm limit tripped in the soak run); the real
  drive does 0.045 mm on the same cycle.
- Cause:   The module handed LinuxCNC the feedback from the previous exchange,
  then exchanged the new packet. The real drive answers each packet at once
  and hm2 reads that answer at the start of the next servo period, so the
  sim's feedback was one period (1 ms) staler: 0.5 mm at 500 mm/s.
- Fix:     Exchange, run the rt cycle in which sserial0 replies, then return
  that reply. The index handshake now compares against the current request.
  Soak cycle on the sim: ferror max 0.040 mm.

## 2026-10-14  hwtest/burnin-sim/sim.txt was cut short by a 64-char line
- Area:    `hwtest/burnin-sim/sim.txt`
- Status:  Fixed
- Symptom: The simulated bus stayed at 300 V although sim.txt set 297 V.
- Cause:   A comment line in sim.txt was 64 characters; hal_parse stops
  there (see "Config/template lines >= 64 chars"), so nothing after it was
  applied. sim.txt is not a template, so the build-time check doesn't see it.
- Fix:     Shorter lines (max 58), and the file now sets the bench motor as
  measured (l 0.0049, r 2.3, j 0.00003) where the config differs.

## 2026-10-14  rt worst case 168.5 us of 200 under LinuxCNC motion
- Area:    F4 rt loop (`hal` rt time), second bench drive, v0.9.18-243
- Status:  Open
- Symptom: First hardware soak run (LinuxCNC moves up to 500 mm/s, console
  checks between cycles): `hal` rt max 168.5 us of the 200 us period (84%).
  Idle and during id_mot it was 104..134 us.
- Cause:   About 119 us of normal rt work (adc0 44 us alone) plus the
  smart-serial frt (priority 0) preempting it: `src/comps/sserial.c`
  ProcessDataRPC busy-waits up to 22 us (28 us in all) for a packet's last
  bytes, once per LinuxCNC period; two packets in one rt cycle make ~170.
  The maxima were set while LinuxCNC started or stopped, not in motion.
  hal's rt time misses the ISR entry delay, and the RT_TOO_LONG check is
  "TCIF set again", so the true margin under LinuxCNC may be only ~2 us.
- Fix:     Not done. Ideas: answer the packet on the next frt tick instead of
  spinning; measure the real deadline from DMA2_Stream0 NDTR at ISR entry
  and exit; sum adc0's packed 16-bit samples with __UADD16 (~30 us less).
- Update 2026-12-14 (SGMAH, f92b5525/729ff32a, reply_mode 1, decode IRQ):
  the max is 122 us from power-on and stays there with the drive alone
  (console, dumps). It jumps to ~182 us within 1 s of hm2 loading (the link
  start), then never rises again: yaskawa_abs0's max 17 -> 59 us, dec_skip
  +213, late_seq +357 in that second. The hm2 setup traffic (sserial idle
  IRQ, priority 2) makes rt end late, the decode interrupt misses its
  deadline, the next rt decodes inline (+42 us) and so ends late too: a chain
  that runs until a short cycle breaks it. That's the 183 us the suite and
  soaks report. The steady-state max under motion is not known: nothing
  resets the maxima after start (a `hal` reset would show it). Options: a
  max reset; or, once the interrupt missed, keep the last position for that
  poll instead of the inline decode (rt ~125 us; costs frames at link start).
  `hal reset` added (host test test_hal_reset): with the link running and the
  drive idle, the max after a reset is ~132 us (66 %), no further dec_skip.
  The soak keeps the start's max as rt_start_max_us and resets after its
  first check; the suite records lcnc_rt_start_max_us and resets in t_link.
  Suite LinuxCNC phase (hw-20261214, motion at 300 mm/s, console traffic,
  enable cycles): link start 182 us, running max 143.3 us (72 %).

## 2026-10-14  rlpsij on the simulated drive: bad psi/J, overspeed in state 5
- Area:    `shared/comps/rlpsij.c`, tested via `servoterm-cli --autotune`
           against `stmbl_host --drive ECMA-C30604FS/stmbl.conf --pty`
- Status:  Fixed (see "rlpsij redesign" below)
- Symptom: True motor r=1.8, psi=0.06, pp=5, j=3e-5, f=0.02. rlpsij gives
  r=1.8005 and polecount=5 (good) but psi=0.026, j=0.0062, d<0. In state 5
  the rotor ran away to 535 rad/s (peak 711 with 1 ms sampling; motor
  max_vel 320 rad/s).
- Cause:   State 4's velocity loop (vel_kp=0.1, vel_ki=0.01) never reaches
  test_vel (rlpsij0.vel stayed ~0.2 rad/s vs 6.28), so the back-EMF fit
  runs near standstill. State 5 applied +-test_cur for 2 s each with no
  speed limit. J used acc = (raw - filtered vel) / period, ~90x too large.
- Fix:     State 5 now reverses torque at +-max_vel (new pin, default
  10 * test_vel, raw velocity) or after vel_time/2, brakes to standstill at
  the end, and computes j per segment as torque integral / velocity change.
  Drive sim peak 70 rad/s (was 535); motsim j 0.000997 for 0.001, 4.9e-5
  for 5e-5. j inherits state 4's psi error. A runaway guard (|vel| >
  2 * max_vel in states 4/5) switches the output off and sets state 7
  (aborted). TODO: state 4 velocity loop / psi.

## 2026-10-14  rlpsij ignores feedback direction (mot_fb_rev)
- Area:    `shared/comps/rlpsij.c`
- Status:  Open
- Symptom: With `rlpsij0.abs_pos_fb = fb_switch0.mot_abs_fb_no_offset` on a
  config with `conf0.mot_fb_rev = 1`, psi came out 0.0079 (true 0.06) and
  j negative; feeding the true shaft angle (`hv0.sim_pos`) gave 0.026.
- Cause:   rlpsij builds com_pos from abs_pos_fb * polecount and has no
  fb_rev input (idpmsm has `fb_rev`), so with reversed feedback the
  commutation turns the wrong way after state 3.
- Fix:     TODO: add an fb_rev pin to rlpsij (as idpmsm) or wire a
  direction-corrected position. Meanwhile this ran away to 518 rad/s in
  state 4; the runaway guard now aborts it (state 7), peak ~127 rad/s
  (trips at 2 * max_vel = 125.7).

## 2026-10-14  servoterm-cli autotune wrote first of duplicate conf0 keys
- Area:    `servoterm-cli/servoterm-cli.c` (`conf_patch`, `autotune_run`)
- Status:  Fixed
- Symptom: After `--autotune` + write, `conf0.j` stayed at the old value: the
  bench config lists `conf0.j` and `conf0.polecount` twice, and only the
  first line was replaced. Negative damping was also written.
- Cause:   loadconf applies lines in order, so the last duplicate wins.
- Fix:     conf_patch replaces the last line for the key, drops earlier
  duplicates, tags it `# autotune <date>`. Non-physical results (r, psi, j
  <= 0, f, d < 0, polecount < 1) are shown as IMPLAUSIBLE and not written.

## 2026-10-14  rlpsij redesign: 20 real motors identified
- Area:    `shared/comps/rlpsij.c`, `host/tests/motor_*.test`
           (`host/tests/gen_motor_tests.py`, motors from `conf/*.txt`)
- Status:  Fixed
- Symptom: On 20 motors (r 0.4-25.5 ohm, j 1.5e-6-3.5e-4, pp 1-5) the old
  rlpsij got r and polecount right but psi wrong on all 20 and j on 19;
  r = 0 on a 25.5 ohm motor; overshoot to 125 rad/s and aborts on very
  light rotors.
- Cause:   (1) state 1 integrator fixed at 10 V/(A*s): ~2.5 s to settle on
  25 ohm, longer than rl_time. (2) psi needed a speed loop with fixed gains
  (kp 0.1, ki 0.01) that cannot hold speed against friction (0.07 A vs
  0.2 A breakaway). (3) At full test_cur a light rotor gains ~240 rad/s
  inside the current loop's ~1 ms rise time. (4) Existing bug: friction was
  never converted from A to Nm and load was multiplied by kt twice.
- Fix:     Gain-scheduled state 1 (settles in ~50 ms for any r); l measured
  in state 2 (voltage square wave at standstill); state 4 = drive segments
  with adaptive current (start test_cur/8, segments >= 10 ms) + coasts,
  psi from a 2-parameter fit uq - r*iq = l'*diq/dt + psi*w_el over all
  samples, j/friction/load/damping from a 4-parameter momentum fit per
  segment; state 5 speed loop tuned from j/kt with the state 4 fit as
  feedforward. vel_kp/vel_ki replaced by vel_bw. New output com_vel for
  hv0.vel. Result: r, psi within 1%, j within 7.4%, friction within 9%,
  l within 7% where l/r >= 0.9 ms, peak speed <= 66 rad/s on all 20.

## 2026-10-14  curpid predictor needs hv0.vel during identification
- Area:    `host/hw/hv.c` (as `stm32f303` curpid), `rlpsij0.com_vel`
- Status:  Note
- Symptom: With rlpsij driving hv0 and hv0.vel unwired (0), the measured
  current fell short of the command at speed (p50b: 0.107 A for 0.375 A
  at 38 rad/s), and in "coasts" (q_cmd 0) held ~ +-friction current.
- Cause:   curpid predicts the next current from the applied voltage minus
  back-EMF computed from hv0.vel * hv0.psi; with vel 0 the predictor is off
  by back-EMF * dt / l. Normal templates wire hv0.vel = vel2.vel.
- Fix:     rlpsij outputs com_vel (electrical speed of com_pos); wire
  `hv0.vel = rlpsij0.com_vel` (host/tests/inc/rlpsij_hv0.txt). The fits
  use the measured current, so they were right anyway; the state 5 speed
  loop was not.

## 2026-10-14  Zero current at speed is not reachable with cur_ind = 0
- Area:    hv current loop (default `cur_ind = 0`, `cur_ff = 0`)
- Status:  Note
- Symptom: Commanding iq = 0 at speed (a "coast") gave -2.5 A of braking
  current on fanuc_a06b; the back-EMF ramps faster than the 1000 rad/s PI
  follows, and the braking it causes feeds the ramp (loop gain ~3.9).
- Cause:   No back-EMF feedforward by default (firmware ls.c defaults).
- Fix:     Identification must not assume i = 0 or settled current: rlpsij
  fits uq - r*iq = l'*diq/dt + psi*w_el over all samples instead.

## 2026-10-14  Identification limits: l at short l/r, damping, 6 decimals
- Area:    `rlpsij0.l`, `rlpsij0.damping`, console pin printing
- Status:  Known
- Symptom: l reads +22..+160% when l/r is 39-260 us; damping (1e-4) reads
  up to 38x off on some motors; j = 1.5e-6 prints as 0.000001.
- Cause:   l/r below ~1 rt period (200 us) is unobservable at 5 kHz.
  Damping torque at test_vel (0.0006 Nm) is lost against friction. The
  console prints pins with %f (6 decimals).
- Fix:     Tests check l only when l/r >= 0.5 ms and read j, l through
  `scale` x1e6. servoterm-cli does not write values < 1e-5 (LOW
  RESOLUTION) and notes the damping/l limits.

## 2026-10-14  pid template: vel2 torque feedforward polecount x too small
- Area:    `conf/template/pid.txt` (vel2), `shared/comps/vel.c`
- Status:  Fixed (sim; check on the bench)
- Symptom: Soak at top speed (288 rad/s, 3000 rad/s^2): festo ran away to
  ~570 rad/s, ferror 0.82 rad; iq_fb had the opposite sign of q_cmd.
  hv0.vel (= vel2.vel) was off from the true electrical speed by up to
  1100 rad/s.
- Cause:   vel2 observes fb_switch0.com_fb (electrical angle) but its
  torque feedforward acc = g * torque / j used j = conf0.j (mechanical)
  with g = 1, so it was polecount x too small. hv0.vel feeds the current
  loop's angle interpolation and, with cur_ind, its back-EMF feedforward.
  Gentle profiles (hwtest/soak: 628 rad/s^2) hide it.
- Fix:     `vel2.g = conf0.polecount` in pid.txt. Peak 306 rad/s, ferror
  0.127 rad (`host/tests/drive_highspeed.test`). mpid.txt's vel0 also
  observes com_fb with a torque input but sets neither j (default 1e-5) nor
  g; not changed (no test covers mpid) - Open.

## 2026-10-14  cur_ind = 0 loses current control at high electrical speed
- Area:    hv current loop, `conf0.cur_ind` (default 0 in all configs)
- Status:  Fixed for wizard configs (2026-11-17); hand-made configs in conf/ still have 0
- Symptom: Bench motor (l 0.023, pp 5) at 288 rad/s: braking current
  requested, current stayed positive, voltage at the 164 V limit; speed
  overshoot to 388 rad/s, ferror 0.71 rad. With cur_ind = 1: 302 rad/s,
  0.12 rad.
- Cause:   Without back-EMF/cross-coupling feedforward, w_el * l (33 ohm at
  1440 rad/s) exceeds the PI's proportional gain cur_bw * l (23 V/A).
- Fix:     The soak sets conf0.cur_ind = 1. The setup wizard sets
  conf0.cur_ff = 1 and cur_ind = 1 from id_pid on (r, psi and j measured):
  SGMAH at 200 rad/s, torque 87 % of the command in the ramps instead of
  43 %, following error 0.48 rad instead of 0.56. Test: servoterm-cli
  `make check` ("build: r and back-EMF feedforward ..."). Not in id_mot:
  "Identification: the motor can lose the track" (7).

## 2026-10-14  id_pid tunes some motors too soft / underdamped
- Area:    `shared/comps/ids.c` (id_pid), `conf/template/id_pid.txt`,
           `host` soak (`make soak`)
- Status:  Fixed (2 causes) / Known (3 motors)
- Symptom: With id_pid gains, 4 of 35 motors failed the soak: rx60_456
  (vel_bw 113), sgmph_01a1 (vel_bw 77, position error fault), syn_spindle
  (vel_bw 70, pos_bw 8.5, ferror 0.7 rad), syn_torque_14p (vel_bw 77,
  speed rings to 2x).
- Cause:   (1) The first cycle starts from rest and costs far more or less
  than later ones, and was compared with a fixed min_cost of
  (max_pos - min_pos)^2 / max_vel * 100 = 400: the spindle's 577 cut vel_bw
  at once; sgmph_01a1's and the torque motor's low first cycle made the
  first step up look 20% worse. (2) The test move is fixed (100 rad/s,
  1000 rad/s^2): the spindle needs 20 Nm (peak 14.4) and the torque motor
  can only reach ~33 rad/s, so the loop saturates and the cost measures
  that. Known: (3) id_pid supplies ideal velocity/acceleration
  feedforward (ff = 1), so only noise is left and on rx60_456 it rises
  with vel_bw past 133; through the real command path (LinuxCNC, vel0
  feedforward) vel_bw 500 is 4x better. ff = 0.5 reaches vel_bw 500 but
  drops pos_bw to ~8. (4) The search only lowers vel_d, from 10 to its
  bound 1, and never revisits a parameter: the torque motor ends
  underdamped (75% speed overshoot). (5) sgmph_01a1's rest error is
  stick-slip (friction / j = 40000 rad/s^2), not tuning.
- Fix:     (1) First cycle is a warm-up (`ids0.rep` cycles, default 1);
  the first scored cycle sets min_cost. (2) New inputs ids0.max_torque,
  ids0.j, ids0.mot_max_vel (linked to conf0.max_force, j, max_vel in
  id_pid.txt) limit the move to half the motor's acceleration and speed;
  `ids0.move_vel` / `move_acc` show what is used. Spindle now 500 / 32.2,
  soak passes (`host/tests/drive_id_pid.test`). sgmph_01a1 and the torque
  motor reach vel_bw 500. (3)-(5) are @todo in gen_soak_tests.py.

## 2026-10-14  stmbl_host script mode on a pipe: replies stay buffered
- Area:    `host/main.c` (`run_script`)
- Status:  Fixed
- Symptom: A program driving `stmbl_host --drive CONF` over stdin/stdout
  (the soak generator's id_pid tuning) waited forever for a reply.
- Cause:   Only serve mode set stdout unbuffered; in script mode stdout on
  a pipe is block-buffered, so replies sat in the buffer.
- Fix:     `run_script` flushes stdout after each line read from stdin
  (file scripts unchanged).

## 2026-10-15  Arm: start-up phasing under gravity load trips POS_ERROR
- Area:    drive commutation at enable (`fb_switch`, incremental encoder),
           `host/arm` (simulated ARC Mate)
- Status:  Known
- Symptom: Simulated arm at a raised pose, no friction: J2's drive faulted
  (fault 5) right after enable, and the brake then let the arm sag.
- Cause:   With an incremental encoder (enc_fb state 1) the drive phases
  (fb_switch current_com_pos 4) by moving the motor; on a gravity-loaded
  joint with the brake released the arm moves during phasing.
- Fix:     Absolute encoders (FANUC serial pulse coders: commutation known
  at power-on); sim `enc_fb0.sim_absolute = 1`. On the real arm with an
  incremental encoder, phase only with the arm supported or at a
  gravity-neutral pose.

## 2026-10-15  Several simulated drives in one process: dlmopen
- Area:    `host/arm` (arm_sim, libstmbl_drive.so)
- Status:  Note
- Symptom: The firmware HAL is one set of globals: one drive per process.
- Cause:   by design (one drive per MCU).
- Fix:     Build the drive as `libstmbl_drive.so` (only `stmbl_sim_*`
  exported) and load it once per drive with `dlmopen(LM_ID_NEWLM)`: each
  copy has its own globals, no source change. No threads in the copies
  (boot with `stmbl_sim_boot`, not `stmbl_sim_open`); flush the copy's own
  stdout via `stmbl_sim_cmd`.

## 2026-10-15  LinuxCNC in the cloud container: build and run notes
- Area:    `hwtest/arcmate-sim`, branch `linuxcnc-bin`
- Status:  Workaround
- Symptom: (1) LinuxCNC master (2.10-pre) changed the HAL C API
  (`hal_float_t` pins gone, `hal_real_t` refs), so `stmbl_sim`/`stmbl_arm`
  do not build; (2) configure picks python3.13 while Boost.Python is 3.12;
  (3) the 2.9 build wants `a2x` (asciidoc/docbook) for man pages;
  (4) `rtapi_app` refuses to run as root; (5) without a tty `linuxcnc`
  writes all output to /tmp/linuxcnc.debug.* (and ~/linuxcnc_debug.txt),
  and a DISPLAY program's stdout is lost; (6) it needs
  `configs/common/linuxcnc.nml`.
- Cause:   as listed.
- Fix:     Build branch 2.9 (the bench runs 2.9.1); `PYTHON_BIN=python3.12
  ./configure ... --disable-gtk2`; a stub a2x on PATH; run as user `lcnc`;
  the test display writes its TAP to a file; pack `configs/common`. See
  `build_linuxcnc.sh` on `linuxcnc-bin` and `hwtest/arcmate-sim/README.md`.
  2026-11-15: the binaries moved to brdmaker/linuxcnc, orphan branches
  `linuxcnc-bin-2.9.10-<date>` (README there: the build, now with real man
  pages); `hwtest/linuxcnc_restore.sh` restores the newest.

## 2026-10-15  Collision residual at standstill: gearbox stiction
- Area:    `shared/robot/collide.c`, `linuxcnc/armcollide`
- Status:  Known
- Symptom: Simulated ARC Mate, detector with the exact model: the
  residual is ~1-4 Nm while moving but 15-25 Nm on J1-J3 at standstill,
  with no contact.
- Cause:   Stiction in the gears holds an unknown part (up to the
  breakaway friction) of the load once a joint stops; the motor torque the
  servo leaves is not the model's.
- Fix:     Thresholds with a stiction band near zero speed (`thresh J thr0
  thr_v thr_s vs`); the detector is less sensitive at rest. Set it from the
  measured floor (MEASUREMENT_PLAN Phase 7).

## 2026-10-15  arm_sim / stmbl_arm: joint offsets taken from the first packet
- Area:    `host/arm/armcore.c` (absolute-encoder offsets)
- Status:  Fixed
- Symptom: LinuxCNC's joint feedback off by up to one motor turn / ratio
  (J2: 1.06 deg) from the true motor angle, depending on start-up order.
- Cause:   The offset (joint = feedback + off) was set at the first
  exchange, where the drive still reports position 0.
- Fix:     Set it at the 5th exchange.

## 2026-10-15  Collision detector false trips under LinuxCNC's trapezoids
- Area:    `shared/robot/collide.c` (thresholds)
- Status:  Fixed
- Symptom: Fine with smooth test moves, but LinuxCNC joint jogs (full
  300 deg/s^2 from standstill, jerk steps) tripped it on the simulated arm.
- Cause:   Three effects of the jerk: (1) model errors (inertia +-15 %)
  scale with the dynamic torque; (2) through elastic gears the rotor runs
  ahead of the link (~arm_jj * qdd, 26 Nm on J1 for ~15 ms) and torque
  coupled from other joints' accelerations hits joints held by stiction;
  (3) the gears ring at ~20 Hz afterwards, longer than the observer's
  1/k. And the residual lags the torque by 1/k, so a threshold following
  the torque instantly drops when the acceleration reverses.
- Fix:     Threshold terms thr_rel * peak(max(|tau - g|, |(M qdd)_j|)) and
  thr_rot * peak(arm_jj |qdd|), peaks decaying over `envelope` (0.15 s).
  Test moves now include LinuxCNC's trapezoids (`jog`, `tmove`).

## 2026-10-15  genserkins: tool orientation at C = +-180 turns J6 a full turn
- Area:    `hwtest/arcmate-sim` (LinuxCNC 2.9 genserkins), arm flange frame
- Status:  Workaround
- Symptom: After a stop LinuxCNC reported the pose with C = +180 (was
  -180); the next G1 ... C-180 is a 360 deg move of C: "Linear move would
  exceed joint 5's negative limit".
- Cause:   A/B/C come from the rotation matrix: at +-180 the sign is
  arbitrary, and LinuxCNC treats C as a linear axis.
- Fix:     Keep working orientations away from +-180: the flange frame is
  turned (J6 theta0 180): the home orientation is A0 B0 C0.

## 2026-10-15  Collision estop request missed by LinuxCNC's I/O controller
- Area:    `linuxcnc/armcollide`, estop chain in `hwtest/arcmate-sim`
- Status:  Fixed
- Symptom: A collision during a program ended with the machine off (task
  state 2), not estop.
- Cause:   `collision` cleared as soon as the drives were disabled: the
  drop of `emc-enable-in` lasted a few ms; iocontrol samples it every
  [EMCIO] CYCLE_TIME (100 ms).
- Fix:     `collision` latched until `armcollide.0.reset` (wired to
  `iocontrol.0.user-request-enable`, the estop reset).

## 2026-10-15  Arm geometry: bodies two links apart overlap by design
- Area:    `shared/robot/geom.c` (self-clearance), `host/arm/arcmate`
- Status:  Note
- Symptom: Self-clearance -92 mm at the home pose.
- Cause:   Only bodies on neighbouring links are skipped (selfskip 1); the
  pedestal (link 0) and the upper arm (link 2) overlap at the shoulder, the
  forearm (3) and the wrist (5) at the wrist.
- Fix:     `selfignore 0 2`, `selfignore 3 4` in the arm's geometry; check a
  new arm's self-clearance at a few poses before relying on it.

## 2026-10-15  Collision prevention: stop-path check, findings
- Area:    `shared/robot/guard.c` (rb_guard_watch), arm soak
- Status:  Note
- Symptom: With prevention on, random joint moves within the joint limits
  were stopped (protective stop) though the true clearance stayed > 50 mm.
- Cause:   (1) The check uses the guard's real stop: with the default 5
  rad/s^2 the fast wrist would coast ~33 deg, into the fold of the torch on
  the forearm. (2) The random targets themselves folded the forearm onto
  the lower arm: with the guessed bodies that happens from q3 ~ 85 deg,
  inside the guessed J3 limit (160).
- Fix:     astop per joint = what the drives can do in a stop (sim: 2 x
  MAX_ACCELERATION); random targets keep q3 <= 60, q2 + q3 <= 110,
  |q5| <= 100. On the real arm: measure J3's range (the hard stop will be
  earlier) and the bodies; check self-clearance over the range.

## 2026-10-15  Collision detector: 20 % model error too tight for fast multi-joint moves
- Area:    `host/arm/arcmate/model_exact.arm` (threl)
- Status:  Fixed
- Symptom: A false collision in a long random-move soak (J2 residual 58 Nm
  against 55 Nm) with J2 and J3 both near 0.7 of their speed limits.
- Cause:   The joint torque swings by ~300 Nm within ~70 ms there (elastic
  gears, coupling); 20 % of the dynamic torque left too little margin.
- Fix:     threl 0.3 on J1-J3 (worst residual/threshold 0.90 over 36 random
  moves); detection tests unchanged.

## 2026-10-15  sserial position feedback is raw while the drive is disabled
- Area:    `shared/comps/sserial.c`, `fb_switch`; `host/arm/arm_sim.c` (gripper)
- Status:  Known
- Symptom: The simulated gripper drive faulted with POS_ERROR at enable, and
  closing reported "gripped" at once, at 78 mm.
- Cause:   While disabled, `fb_switch` makes the drive's command track
  LinuxCNC's command, not the motor, and sserial's pos_fb is the raw
  `mot_fb_no_offset` plus revolutions (linrev) scaled by the `scale` LinuxCNC
  sends. arm_sim sent the gripper's command and scale only while enabled, so
  the scale was 0 while disabled. At enable the raw encoder fraction (9.4
  turns) then appeared as a position jump. The arm joints only escaped
  because their motors sit at whole turns at home.
- Fix:     LinuxCNC (and arm_sim) must keep sending pos_cmd = feedback and
  the scale while disabled. The gripper block in arm_sim's servo now runs
  before the `!en` return.

## 2026-10-15  stmbl config files take no comments
- Area:    drive config (`host/arm/arcmate/gripper.conf`), `shared/config.c`
- Status:  Known
- Symptom: `conf0.max_sat = 0` in gripper.conf had no effect
  (`conf0.max_sat` read back 0.2), so the gripper still saturation-faulted.
- Cause:   `#` comment lines in the config break the boot's parsing of the
  lines after them. Nothing is reported, since the boot echo is silenced
  in armcore.
- Fix:     Keep configs comment-free and put notes in the `.tool` / `.arm`
  file. armcore strips comments only from the sim file.

## 2026-10-15  Gripper drive: holding a part is saturation, squeeze vs max_pos_error
- Area:    `host/arm/arcmate/gripper.conf`, `shared/robot/gripper.c`
- Status:  Note
- Symptom: Gripping faulted the drive after 0.2 s with SAT_ERROR (fault 6).
  A 4 mm squeeze gave POS_ERROR (fault 5).
- Cause:   A gripper holds its fingers at the current limit (the grip force)
  for as long as it holds a part, and the default `max_sat` is 0.2 s. A
  squeeze is a following error: 4 mm of gap is 0.5 motor turns (8 mm/turn),
  over the stock `max_pos_error` of 1.5 rad (1.9 mm).
- Fix:     gripper.conf sets `conf0.max_sat = 0`. Squeeze is 1.2 mm and
  lost_tol 0.8 mm: a part slipping out still lets the fingers close past
  lost_tol (LOST).

## 2026-10-15  Payload check: no measurement at standstill; accuracy = model floor
- Area:    `shared/robot/gripper.c` (rb_grip_payload)
- Status:  Note
- Symptom: Measured after the grip at standstill, a 2 kg part read 4.2 kg
  (5.7 kg relative to a pre-grip baseline). The 6-DOF flange wrench gave
  2.6 kg even with the exact model.
- Cause:   1. At standstill, static friction takes an unknown share of a new
  load: J2's gear torque rose 2.2 Nm of the ~12 Nm expected.
  2. The flange wrench has 6 unknowns, so every joint's model error becomes
  mass (J5's 0.8 Nm alone reads 0.8 kg).
  3. On the lift itself the residual floor (J3 ~2 Nm exact, ~5 Nm perturbed)
  is a constant offset: +0.3 / +0.8 kg for any mass from 0.5 to 4 kg.
- Fix:     On a grip the model takes the declared part at once. The mass is
  checked while moving: a 1-parameter least-squares fit (r = dm * gravity
  torque per kg at the part's centre of mass) over the joints faster than
  0.15 rad/s (3x the Stribeck speed). Tolerance is 1 kg; a smaller error
  stays under the collision thresholds anyway.

## 2026-10-15  arcmate.arm split into arm + tool; readers without `include`
- Area:    `host/arm/arcmate/*.arm`, `*.tool`, `host/tests/robot/test_robot.c`
- Status:  Note
- Symptom: The genserkins cross-check in test_robot failed (no DH read) once
  arcmate.arm became `include arcmate_base.arm` + `include torch.tool`.
- Cause:   armcore supports `include`, but test_robot's DH reader and
  `rb_collide_load` (a `detector` file) do not.
- Fix:     test_robot reads arcmate_base.arm. Detector models stay
  self-contained (model_exact.arm, model_perturbed.arm).

## 2026-10-15  Gripper housing vs forearm: self-clearance at low poses
- Area:    `hwtest/arcmate-sim/cell_grip.txt`, `host/arm/arcmate/gripper.tool`
- Status:  Known (guessed geometry)
- Symptom: In lcnc_grip_test, a G0 to the flange at (850, 50, 1050) mm,
  flange up, was stopped by collision prevention (armguard reason 2).
- Cause:   With the flange up, lower poses tilt the forearm. The gripper
  housing (r 45 mm, vs the torch's 25 mm) then comes within the 10 mm
  margin of the forearm capsule. Both bodies are guesses.
- Fix:     The test's second part sits higher (flange at z 1200). Re-check
  once the real housing and forearm are measured.

## 2026-10-15  Tool changer docks: flange-up hits the forearm, flange-forward is the wrist singularity
- Area:    `host/arm/arcmate/tools.txt`, `arcmate_changer.arm`
- Status:  Known (guessed geometry)
- Symptom: Flange-up docks at z 1050 caused protective stops: the forearm
  vs the changer plate, with self-clearance 10 mm at z 1000 and negative
  at 950. With docks flange-forward (B 90), J4 overspeed-faulted (off 1)
  moving to a part.
- Cause:   Flange up at low poses tilts the forearm towards the plate.
  Flange forward with the forearm level is J5 = 0, the wrist singularity:
  a small Cartesian change spins J4 and J6.
- Fix:     Docks and working poses at B 45 (J5 -41 to -66 deg, clearance
  56 mm or more). Changer plate r 40 mm. Re-check with the real geometry.

## 2026-10-15  LinuxCNC 2.9: tool TCP through switchable kinematics works
- Area:    `linuxcnc/armkins`, `hwtest/arcmate-sim/toolchange.ngc`
- Status:  Note
- Symptom: genserkins has no tool orientation, and a TCP change mid-program
  would make the Cartesian position jump.
- Cause:   --
- Fix:     armkins exports kinematicsSwitchable() / kinematicsSwitch(type)
  with type = tool ID. `M68 E3 Q<tool>` drives motion.switchkins-type, then
  `M66 E0 L0`: motion recomputes the Cartesian position from the joints
  and the interpreter resyncs (checked: the position jumps to the TCP,
  later moves are clean, back to 0 too). M64/M65/M68 are immediate (not
  queued with motion), so each needs an `M66 E0 L0` before it, or the lock
  would open while the arm still moves into the dock.

## 2026-10-15  armtool: kinematics check tripped on the settling at enable
- Area:    `linuxcnc/armtool/armtool.c`
- Status:  Fixed
- Symptom: After a lost tool, the machine went straight back to estop at
  enable (reason 5), so the kinematics could not be put back to the flange.
- Cause:   "Moving" was any joint over 0.01 deg/s; the settling after
  enable exceeds that.
- Fix:     Moving = a joint over 0.1 deg in 50 ms. Standing still, the
  operator can set `M68 E3 Q0`, `M66 E0 L0`, `M61 Q0`.
## 2026-10-15  pe (power estimation) was never loaded and computed wrong
- Area:    `shared/comps/pe.c`, `conf/template/pid.txt`, `mpid.txt`
- Status:  Fixed
- Symptom: The pid/mpid templates set `pe0.*`, but the component was never
  loaded. Its AC power was `ud*id + ud*id`, its copper loss `3 / 2 * ...`
  (integer division: 1), and ud / uq were wired to 0.
- Cause:   An unfinished component.
- Fix:     3/2 (ud id + uq iq) from hv0's dq feedback (amplitude-invariant
  Clarke); copper loss 1.5 R i^2; new `p_in` (input power: over the
  inverter efficiency, plus idle draw); loaded in pid / mpid. Checked
  against the simulated motor: 0.7 % under torque * speed + copper loss
  (host/tests/drive_power.test).

## 2026-10-15  Smart-serial table: a new field moves scale_address (300 -> 324)
- Area:    `src/comps/sserial.c`, `tools/gentable.c`
- Status:  Note
- Symptom: --
- Cause:   The descriptor table is generated by tools/gentable.c, and the
  global `scale` parameter's address follows the process data records.
  Adding `power` (signed, after `current`, so byte aligned) moved it from
  300 to 324. hostmot2 reads the table at start, so LinuxCNC needs no
  change, but the drive and the table must match.
- Fix:     Edit gentable.c and paste its output; host/tests/
  check_sserial_table.py fails if the C file and the generator disagree,
  or if a byte field is not byte aligned. Input data is 88 bits (power is 8
  bit, see below): 8 left under the 96 of older Mesa sserial firmware
  (sserialb: 224), for the console.

## 2026-10-15  host sim files: a line over 63 characters ends the parse
- Area:    `host/drive.c` (sim extra, `--sim` / stmbl_sim `sim=`)
- Status:  Known
- Symptom: Settings appended to hwtest/burnin-sim/sim.txt had no effect.
- Cause:   The drive's HAL parser stops at a line longer than 63
  characters, a comment line included. sim.txt says so; easy to miss.
- Fix:     Keep sim file lines short (sim_quota_test.txt).

## 2026-10-16  Smart-serial power in 8 bits: noise-shaped, 20 W a step
- Area:    `shared/sserial_q.h`, `src/comps/sserial.c`, `tools/gentable.c`
- Status:  Note
- Symptom: --
- Cause:   At 16 bits, power plus a console field no longer fit old Mesa
  bitfiles (96 bits a direction).
- Fix:     power is 8 bit signed, full scale 2560 W: hostmot2 decodes raw /
  128 * full scale, so 20 W a step exactly, readable to +-2540 W (stmbl's
  2 kW plus headroom). Rounding carries each frame's error into the next
  (ssq_encode), so one frame is within a step, but the average is the
  drive's: 15 W idle reads 0 / 20 W per frame and 14.6 W averaged; the
  fuse model and the energy meter integrate it (burn-in quota test
  unchanged: 1.186 vs 1.189 Wh). Read one frame of `power` as coarse; use
  `powerquota.0.total-power-avg` for a reading.

## 2026-10-16  tools/gentable.c crashed when no padding was needed
- Area:    `tools/gentable.c`
- Status:  Fixed
- Symptom: Adding the 10-bit console fields made gentable segfault.
- Cause:   The padding records were added with `if(bits % 8)
  ADD_PROCESS_VAR(...)` without braces, but ADD_PROCESS_VAR is several
  statements. Only the first was conditional; the bit counting ran anyway
  on an uninitialised table entry. It never showed while padding was
  always needed.
- Fix:     Braces. The console fields now fill 80 / 96 bits exactly.

## 2026-10-16  Console over smart-serial: hm2 pin names, CRC before the reply
- Area:    `src/comps/sserial.c`, `shared/sscon.c`, `linuxcnc/sserialterm`
- Status:  Note
- Symptom: --
- Cause:   hostmot2 names a pin after its record, with no direction
  prefix, so two records called `con` would collide. The firmware built
  its reply before checking the request's CRC.
- Fix:     Records `con_cmd` / `con_fb`, like pos_cmd / pos_fb. The CRC is
  checked first, and only a valid request steps the console. The F3 build
  shares term.c but has no console: weak references there.

## 2026-10-16  setsserial flash skips all-zero blocks
- Area:    `shared/lbp_flash.c`, `tools/mkssfw.py`
- Status:  Workaround
- Symptom: (host model) an all-zero 16 kB block in the image reads 0xFF
  on the device after `setsserial flash`.
- Cause:   setsserial skips blocks of zeros (neither erase nor write), and
  the device erases a whole sector at the first block written into it.
- Fix:     `tools/mkssfw.py` (`make ssfw`) refuses an application with an
  all-zero erase block. Otherwise the CRC check keeps the bootloader from
  starting it, which is safe but confusing. See
  docs/sserial_bootloader.md.

## 2026-10-16  Flash erase/program stalls the whole F4 (single bank)
- Area:    `bootloader/src/main.c`, `shared/comps/fwup.c`, `src/fwup_f4.c`,
  `src/config.c` (`flashsaveconf`, `hardboot`)
- Status:  Workaround
- Symptom: (design) an in-band update that erases staging sectors while the
  drive runs would stop the rt/frt interrupts for 1-2 s (128 kB sector).
  HAL would stop with RT_TOO_LONG or FRT_TOO_LONG, and hm2 would drop the
  smart-serial remote. During `setsserial flash`, an erase commit outlasts
  hostmot2's 1 s wait for the cookie ("Timeout waiting for CMD to clear").
- Cause:   STM32F405 and G431 have one flash bank. While it erases or
  programs, every instruction fetch from flash waits, including vector
  fetches and ISRs. Typical times: 16 kB 0.25 s, 128 kB 1 s (max 2 s), one
  word 16 us (max 100 us). `flashsaveconf` already stalls ~0.25 s today.
- Fix:     The application never erases staging; the bootloader leaves it
  blank (`fwst_boot`). fwup programs one word per rt period and only while
  `fwup0.en` (`fault0.en_out`) is 0. `hal.flash_grace` makes the rt/frt ISRs
  tolerate a late period after a word write instead of stopping HAL. The
  smart-serial loader erases the application area before answering
  anything (`lbpf_erase_all`), so erase commits find blank blocks
  (`lbpf_erase_lazy`). Only a re-run over stale data costs one timed-out
  setsserial run. Its RX uses DMA, so bytes received during a stall are
  kept. None of this has been tried on hardware yet.

## 2026-10-16  Console lines are 63 characters at most
- Area:    `shared/comps/term.c` (64-byte line buffers), `shared/commands.c`
  (`call_cmd`: `sscanf` into `char a[64]` without a width)
- Status:  Known
- Symptom: Longer console lines can't be sent. `call_cmd` also has no
  `sscanf` width, so a longer argument from another path would overflow
  `a[64]`.
- Cause:   Fixed 64-byte buffers.
- Fix:     fwdata lines carry 30 bytes each (60 characters, `FWUP_LINE`).
  Widths in `call_cmd`'s `sscanf` would be a cheap hardening.

## 2026-10-16  In-band update speed over the smart-serial console
- Area:    `servoterm-cli --update`, `shared/sscon.c`
- Status:  Note
- Symptom: Over sserialterm, 3 kB took 9.7 s in the LinuxCNC simulation
  (~350 B/s once running). A 345 kB application would take ~15 min. Over the
  simulator's USB-like pty it ran at ~4.5 kB/s (20 kB in 4.6 s).
- Cause:   The console moves one byte per servo period (1 kHz). A fwdata
  line is 61 characters for 30 image bytes, plus the replies. servoterm-cli
  keeps 3 lines in flight; sscon's RX buffer is 256 bytes.
- Fix:     Acceptable for unattended updates. A binary fwdata (no base64)
  or a wider console field would roughly halve the time.

## 2026-10-16  Capture scope: pre = 1 lost the trigger sample
- Area:    `shared/comps/scope.c` (`do_arm`)
- Status:  Fixed
- Symptom: With `scope0.pre = 1`, the dump said `pre=4096` (n = 4096), an
  index past the end, and the trigger sample was not in the capture.
  servoterm-cli's t = 0 pointed beyond the last row.
- Cause:   post = depth - pre*depth = 0, but the trigger sample itself
  counts as the first post sample.
- Fix:     post is at least 1: with pre = 1 the trigger sample is the last
  (index depth - 1). Auto mode (2) now re-arms after a dump like normal
  mode. Both are checked in `host/tests/test_scope.py`.

## 2026-10-19  fbtest Uno: bootloader loses sync when powered from fb1
- Area:    `hwtest/fbtest` (Arduino Uno on the drive's fb1 RJ45)
- Status:  Workaround
- Symptom: avrdude and a hand-written STK500 uploader both failed. Short
  optiboot commands worked; 128-byte page writes got no reply, page reads
  stopped early, stray `00` bytes appeared, and the loader stayed dead until
  the next reset. Nothing reached flash.
- Cause:   The Uno had fb1 pin 7 (5.19 V) on its 5V pin as well as USB power.
  With pin 7 removed it flashed first time. Not pinned down further: two
  supplies on the 5V net, or a ground/supply loop through the drive.
- Fix:     Power the fixture from USB only (`hwtest/fbtest/README.md`).
  `uno_flash.py` also waits 0.25 s after the reset before syncing (a byte
  sent while optiboot starts makes it reset itself). No automated test: a
  bench wiring fault.

## 2026-10-19  A digit in a comp name makes its pins unreachable
- Area:    `shared/hal.c` (console pin parser), `tools/create_hal_tbl.py`
- Status:  Fixed
- Symptom: a new comp `fb1_out` loaded and showed in `list`, but every
  `fb1_out0.<pin>` read or write answered `not found`.
- Cause:   the console parses `<comp><instance>.<pin>` with
  `%[a-zA-Z_]%li`: `fb1_out0` is comp `fb`, instance 1. (`hx711` is named
  `hx` for the same reason.)
- Fix:     the comp is `fbtx`; `create_hal_tbl.py` now refuses a comp name
  with anything but letters and `_`. Test: `host/tests/test_comp_names.py`
  (in `make -C host check`).

## 2026-10-16  brdstepper: TIM1 CH4 and FDCAN pins collide with USB on the G4
- Area:    `docs/brdstepper_hw.md` (pin plan)
- Status:  Note
- Symptom: On the 48-pin STM32G431/G473/G474, TIM1_CH4 exists only on PA11
  (USB D-), and FDCAN1 only on PA11/PA12 (USB) or PB8 (BOOT0)/PB9.
- Cause:   The pin multiplexing of the UFQFPN-48 package (ST pin data).
- Fix:     Coil B's second PWM input goes to TIM8_CH1 (PC6), synchronised
  to TIM1. CAN goes on PB8/PB9, with the option bytes set (nSWBOOT0 = 0,
  nBOOT0 = 1) so the pin's idle-high CAN RX does not start the ROM
  bootloader.


## 2026-10-16  DRV8876 IPROPI: low side only, one direction only
- Area:    brdstepper current sensing (`shared/bip_loop.c` `bip_sense`,
  `host/hw/hv.c` sim_sense, `docs/brdstepper_hw.md`)
- Status:  Workaround (datasheet-confirmed, simulated; to verify on the board)
- Symptom: (design) a single IPROPI sample cannot give a signed coil
  current, and a stepper's coil currents change sign every electrical turn.
- Cause:   DRV8876 datasheet SLVSDS7B 7.3.3.1: IPROPI mirrors the LOW-side
  MOSFETs, only for current flowing drain to source. Driving, it reads the
  current if it flows the way the bridge drives, else 0. In brake (both low
  sides on, slow decay) it reads the magnitude.
- Fix:     Sample twice per PWM period, in the drive window and in the brake
  window (forward = IN1 high and IN2 PWM, the bridge braking around the
  counter's top). Drive sample ~ brake sample means the current flows with
  the drive; drive 0 and brake > 0 means against it. If the drive window is
  too short to sample, take the sign from the current command. Below a
  noise floor, read 0: the rectified |noise| from the brake window otherwise
  biases the loop. That bias held the motor ~36 mrad (about a full step)
  off position before the floor was added to every branch. In simulation,
  with 5 mA noise, the result matches ideal sensing except at slow speed
  (detent-compensated ripple ~820 vs ~310 rad/s^2). Bidirectional shunt
  amplifiers would avoid all this, at the cost of parts and space.

## 2026-10-16  DRV8876 datasheet corrections (gain, offset, delays, IMODE)
- Area:    `brdstepper/inc/brd.h`, `brdstepper/comps/hv.c`, `shared/bip_loop.c`
  (bip_cal), `host/hw/hv.c`, `docs/brdstepper_hw.md` (parts)
- Status:  Fixed (simulated; to verify on the board)
- Symptom: Before the datasheet (SLVSDS7B), the design assumed AIPROPI
  450 uA/A, with 4.7 kOhm for 1.5 A: 7 V, past the ADC and the VREF clamp.
  In simulation at the datasheet's IPROPI offset limit (7.5 mA), the
  slow-speed ripple went from ~750 to ~9200 rad/s^2.
- Cause:   The datasheet gives AIPROPI 1000 uA/A, an offset of up to
  +-7.5 mA at low current, tPD 0.65 us, tDELAY 1.6 us, and RDS(on)
  0.35 + 0.35 Ohm. In the cycle-by-cycle IMODEs nFAULT also flags plain
  chopping. Input 00 is coast and 11 is brake.
- Fix:     RIPROPI 2.0 kOhm (1.65 A full scale) and an IPROPI cap of at most
  100 pF. PMODE high, IMODE open (fixed off-time, latched overcurrent,
  nFAULT for faults only). sense_window 0.12, max_duty 0.88. Disabled
  means coast (CCR > ARR), not brake. nSLEEP stays high and only pulses
  1.2 ms to clear a latched fault, then the driver gets 1.2 ms (tWAKE)
  before it is driven. An IPROPI offset calibration (bip_cal) runs at
  each enable: braking, rotor still, zero current. With it the
  worst-case ripple is ~1360 rad/s^2 (stepper_ipropi_worst.test). The
  simulator models the 0.7 Ohm bridge, the offset and the gain error.

## 2026-10-16  G4 flash: 64-bit units, each programmed once
- Area:    `shared/fwstage.c` (prog_size, the 24-byte header), `brdstepper/src/flash.c`
- Status:  Fixed
- Symptom: (design) the staging code programmed 32-bit words and later
  turned the header's state word from all ones to 0 in place. The G4
  programs 64-bit double words only, each once until erased (ECC), so
  neither works there.
- Cause:   Flash with ECC: a double word cannot be programmed twice.
- Fix:     fwst_t.prog_size (4 for the F4, 8 for the G4). Data goes in
  whole aligned units, the tail padded with 0xff. The header is 24 bytes:
  magic, size, CRC32, then a state unit of its own at offset 16, which
  stays erased until the bootloader marks the update done.
  `test_bootloader` checks it on a model of the G4 flash that refuses a
  second program of a unit.

## 2026-10-16  CAN on stmbl v4.0: no transceiver; classic and FD don't mix
- Area:    `hw/kicad/v4.0` (P10), `docs/can_support.md`
- Status:  Note
- Symptom: (investigation) the v4.0 schematic has CAN_TX / CAN_RX nets,
  but the board has no CAN transceiver.
- Cause:   The F405's CAN1 (PD1 TX, PD0 RX) only goes, through the ESD
  array U20, to the 2x6 header P10 (pins 5 and 7, next to SWD, CMD lines,
  +5V, +24V). bxCAN is classic CAN only, and not FD-tolerant: it errors
  CAN FD frames on the bus.
- Fix:     CAN on a v4.0 board needs a plug-on transceiver board on P10.
  stmbl v4.0 and FD brdsteppers need separate buses, or all classic.

## 2026-10-17  MCP2515 in the servo loop: filters, priorities, bus time
- Area:    `linuxcnc/stmblcan` (mcp2515.c, stmblcan_bus.c), `host/tests/test_stmblcan.c`
- Status:  Note (simulated; not yet on a Pi)
- Symptom: (simulation) without acceptance filters, a foreign device whose
  frames have higher priority than the feedback (0x050 vs 0x18x) took
  both MCP2515 receive buffers every period. No feedback got through, and
  the drives never became present. With filters, 3 such 8-byte frames a
  period still made drives miss periods.
- Cause:   The MCP2515 has 2 receive buffers, and the higher-priority
  frames reach them first. The 3-frame flood is bus time: 405 us on top of
  the period's own 605 us is more than 1 ms.
- Fix:     Accept only the expected feedback IDs (RXB0's two filters, with
  rollover, so both buffers serve them). Bus time can only be fixed by
  keeping foreign traffic off the servo buses, or giving it lower
  priority and less volume.

## 2026-10-17  stmblcan: a bus's period has to fit the MCP2515
- Area:    `linuxcnc/stmblcan` (stmblcan_bus_check), description files
- Status:  Note
- Symptom: (design) a description file can ask for more frames per period
  than the MCP2515 can hold: 2 drives plus a foreign I/O module need 4
  frames out and 3 in.
- Cause:   3 transmit buffers (SYNC included) and 2 receive buffers,
  serviced once per servo period.
- Fix:     stmblcan_bus_check refuses such a bus at load, with the reason.
  Frames with "every N" are staggered over the periods. Spread devices
  over the buses, or lower their rates.

## 2026-10-17  Index homing: the switched position reached the link a cycle late
- Area:    `conf/template/sserial.txt`, `can.txt`, `conf/haas_spindle_slip_uf.txt` (rt_prio), `shared/comps/idx_home.c`
- Status:  Fixed (simulated, both links; to be confirmed on a real drive)
- Symptom: Index homing (HOME_USE_INDEX) with joint.N.index-enable wired:
  the feedback that cleared index-enable still had the old position, and
  the next one was index-relative. LinuxCNC latched the home off by the
  whole switch (11 mm in host/tests/index_link.test), then the jump
  tripped the following error.
- Cause:   idx_home0 (rt_prio 2.3) ran after linrev0 (2.1), whose fb_in it
  feeds. index_clear reached the link comp (2.0) one rt cycle before the
  switched position did, and over smart-serial and CAN alike.
- Fix:     idx_home0.rt_prio = 2.05, so it runs before linrev0. Tests:
  host/tests/index_link.test (smart-serial), can_index.test (CAN).

## 2026-10-17  Index homing: the drive's loop kept the old command coordinates
- Area:    `shared/comps/idx_home.c` (cmd_offset), `shared/comps/linrev.c`, templates
- Status:  Fixed (simulated, both links; to be confirmed on a real drive)
- Symptom: After a correct index latch, the motor ran away from the
  command by fb_abs - fb (1 mm on the burn-in config: mot_fb_offset at
  10 mm/rev), which tripped the following error at FERROR 1.
- Cause:   At the index, idx_home switches the reported position from fb
  (raw encoder angle) to fb_abs (index-relative), and LinuxCNC moves its
  command into those coordinates. fb_switch still closes the position
  loop on the raw angle plus the offset taken at enable, so it read the
  moved command in the old coordinates.
- Fix:     idx_home0.cmd_offset = fb_abs - fb, active from the command that
  drops index_en (LinuxCNC re-based in that same packet).
  linrev0.cmd_offset takes it off cmd_out. When unconnected it is 0, so
  configs without index homing are unchanged. Tests as above
  (lcncindex.ferr), and hwtest/burnin-sim `make test-can` homes on the index.

## 2026-10-17  can comp: index_out gated by index_clear never finished homing
- Area:    `shared/comps/can.c`
- Status:  Fixed
- Symptom: Over CAN, the drive found the index (position switched) but
  index-enable never cleared; the following error tripped.
- Cause:   index_out = index_enable && !index_clear: idx_home saw index_en
  drop the cycle after it set index_clear, cleared it again, and the
  feedback went back to "searching".
- Fix:     index_out = index_enable, as src/comps/sserial.c does.

## 2026-10-17  stmblcan: vel_scale clips vel-cmd silently
- Area:    `linuxcnc/stmblcan` (vel-clipped pin), `can0.vel_scale`
- Status:  Note
- Symptom: The burn-in machine over CAN (rapids at 500 mm/s) tripped the
  following error on the first rapid.
- Cause:   vel-cmd goes over the wire as int16 with full scale vel_scale
  (default 100), so 500 was clipped to 100 and the drive's velocity
  feedforward was wrong.
- Fix:     Set can0.vel_scale above the fastest joint speed (the burn-in
  sim uses 600); stmblcan takes it from the drive (discover=1). The
  stmblcan.B.N.vel-clipped pin counts clipped periods, so check that it
  stays 0.

## 2026-10-18  No emergency braking: every fault coasted the motor
- Area:    `shared/comps/fault.c`, `qstop.c`, `dbrake.c`, `conf/template/pid.txt`, `pmsm.txt`
- Status:  Fixed (simulated; not yet on hardware)
- Symptom: Any fault, a lost link or a disable switched the power stage off
  at once: a moving axis coasted (burn-in axis from 300 mm/s: 26 mm,
  180 ms).
- Cause:   fault.c only had "outputs off". fault0.dc_brake was computed but
  unused.
- Fix:     Per-cause stop modes in fault.c (cmd_stop, en_stop, fb_stop,
  err_stop; stop_time):
  - qstop: a planned S-curve stop on the feedback (3 mm);
  - dbrake: a virtual resistor in voltage mode, needing no angle, for
    feedback faults (5 mm);
  - HV faults still coast.
  docs/emergency_stop.md; host/tests/estop_*.test.

## 2026-10-18  Link loss arrives as a disable first
- Area:    `shared/comps/fault.c`, sserial / can link components
- Status:  Fixed
- Symptom: With en_stop = 0, a lost link coasted although cmd_stop = 1.
- Cause:   On timeout the link component drops enable in the same cycle
  as it sets its error, so fault0 saw ENABLED -> DISABLED before the
  filtered CMD error.
- Fix:     Enable dropping while fault0.cmd_error is set counts as a link
  loss (cmd_stop).

## 2026-10-18  vel_int: the first command after a standstill was zeroed
- Area:    `shared/comps/vel_int.c`
- Status:  Fixed
- Symptom: (found through qstop's hold2) vel_int0.error flickered for one
  rt cycle at the start of every move after a standstill.
- Cause:   The watchdog test (counter > wd && v != 0) ran before the new
  command reset the counter. The counter runs on while the same packet
  repeats at a standstill, so the first moving packet had its velocity
  zeroed and was flagged.
- Fix:     A new command is never a timeout (!new_cmd in the test). It shifts
  timing by a cycle: index_link.test's jump limit is now 5 encoder counts
  (it was one), and it exposed the next entry.

## 2026-10-18  brdstepper: detent compensation stick-slips with worst-case IPROPI
- Area:    `shared/comps/stp_ttc.c` (detent), `host/tests/stepper_ipropi_worst*.test`
- Status:  Open
- Symptom: At 0.2 rev/s with the DRV8876's worst-case IPROPI errors,
  switching stp_ttc0.detent on mid-move stick-slips in most phases. The
  following error sits at ~0.055 rad with ~0.2 A, then jerks: ~10000
  rad/s^2 of acceleration span, against ~1360 when it doesn't.
- Cause:   Not found. It is phase-dependent: on the code before the
  emergency-braking branch, shifting the test's start by 1..7 rt cycles
  passed 2 of 6. The test passed by luck.
- Fix:     The check moved to stepper_ipropi_worst_detent.test (@todo). Look
  at the current loop's dead zone (B's negative offset reads 0) together
  with the detent compensation at low speed.

## 2026-10-18  Velocity observer lags at high decelerations (quick stop rings)
- Area:    `shared/comps/vel.c` (vel1), `shared/comps/qstop.c`
- Status:  Known
- Symptom: A quick stop near the motor's capability over-brakes and rings
  (burn-in motor from 188 rad/s at 80 %: down to -117 rad/s). pid's
  vel_fb ran ~2 ms behind the real velocity.
- Cause:   vel1 passes its torque feedforward through a 50 Hz high-pass
  (acc - lowpass(acc)). A sustained deceleration is tracked by its PLL
  (w = 1000) alone, which lags by about dec / w. LinuxCNC's moves (a few
  hundred rad/s^2) don't notice.
- Fix:     qstop brakes at 30 % of capability with a 3 ms S-curve by default
  (3.1 mm, 0.01 rad of reverse travel). Harder stops would need the
  observer to keep its torque feedforward during a stop.

## 2026-10-18  A failed encoder drives the motor for 1 ms before the fault
- Area:    `shared/comps/fault.c` (err_filter on mot_fb_error), `shared/comps/dbrake.c`
- Status:  Fixed (simulated)
- Symptom: (simulation) after enc_fb0.sim_fail at 188 rad/s, the 5 rt
  cycles until MOT_FB_ERROR commutated on the frozen angle: uq rose to
  114 V and the current to ~2 A in the wrong direction, before dbrake
  took over.
- Cause:   err_filter needs 5 cycles. Commutation keeps the last angle.
  Even a zero current command can't be held in that frame at speed: on
  rx60_123 the current still rose to 3 A.
- Fix:     dbrake0.en_out gates hv0.en: the bridge is off while the raw
  feedback error is set (fb_err0/1 = fault0.mot/com_fb_error), until the
  filter decides. A glitch just resumes.

## 2026-10-18  F3: the config index allowed one word past the array
- Area:    `stm32f303/src/comps/ls.c` (WRITE_CONF / READ_CONF)
- Status:  Fixed (compiles; not run on an F3)
- Symptom: none seen; found by reading the code.
- Cause:   `CLAMP(a, 0, sizeof(config) / 4)` lets a == 9 through, one past
  the 9 floats, so a WRITE_CONF there writes past `config`. Today's F4
  never sends 9, but an F4 with a longer config (another version) would.
- Fix:     `sizeof(config) / 4 - 1`. New F3 features must still not add
  config words without a version check: an older F3 has this bug. That is
  why brake_on_loss is a spare flag bit.

## 2026-10-18  F3 voltage mode clamps current by lowering the voltage
- Area:    `shared/comps/curpid.c` (VOLT_MODE), dynamic braking
- Status:  Fixed (simulated; needs the F3 firmware)
- Symptom: The ebrake suite: on manutec_r15_1 (0.4 ohm, 2 mH) the brake
  current went to 24 A against a 5.25 A limit.
- Cause:   Above max_cur, curpid scales the commanded voltage down (kci
  500). For u = -rv * i that is less resistance, so more current; the
  scale ran to 0, a plain short at the motor's short-circuit current.
  Keeping the brake at 0.9 * max_cur didn't help once a transient crossed
  max_cur.
- Fix:     curpid0.brake (on the F3: ls0.vbrake = flags.brake from the F4's
  dbrake, or the F3's own brake) applies only the voltage limit. An older
  F3 ignores the flag. host/hw/hv.c models the clamp and the flag.

## 2026-10-18  The F3 brakes when the F4 is lost (LV side gone)
- Area:    `stm32f303/src/comps/ls.c`, `shared/vbrake.h`, `src/comps/hv.c`, `shared/common.h`
- Status:  Fixed (simulated; F3 not yet run)
- Symptom: With the F4 crashed, reset or unpowered while enabled, the F3
  switched off on its packet timeout and the motor coasted (25 mm in the
  simulator).
- Cause:   Only the F4 knew how to stop. The HV side keeps running, though:
  it is powered from the DC bus (hv_supply.sch: LNK304, ACT4088).
- Fix:     The packet flag brake_on_loss (a spare bit, compatible both
  ways), set by the pmsm template. On timeout, if the last packet enabled
  the drive, the F3 runs the shared/vbrake.h brake itself until the current
  has died down (6 mm). host: hv0.sim_f4_dead, estop_f4dead*.test.

## 2026-10-18  A power cap on the dynamic brake can't work with a current limit
- Area:    `shared/vbrake.h`, `conf0.max_hv_power`
- Status:  Note
- Symptom: Capping the brake's bus power (1.5 rv i^2) at 20 W let the current
  reach 4.3 A against a 1.8 A target; applied only below the target, the
  brake chattered and nothing changed.
- Cause:   rv rises only to hold the current down, so any cap on the power it
  puts into the bus lets the current rise.
- Fix:     The current comes first (overcurrent destroys the stage at once);
  the bus has high_dc_volt, max_dc_volt and the F3's ABS_MAX_VOLT.
  conf0.max_hv_power limits the quick stop's regenerated power
  (qstop0.max_power), where it does work.

## 2026-10-18  Virtual-resistor brake unstable on low-inductance motors
- Area:    `shared/vbrake.h`
- Status:  Fixed (simulated)
- Symptom: The ebrake suite: on the Yaskawa r2aa06020f (2.7 ohm, 0.7 mH) the
  brake voltage flipped sign every rt cycle (+-164 V) and the current rang
  at ~15 A against 5.6 A.
- Cause:   u = -rv * i is applied a delay after i was measured (2 F4 rt
  periods). With L / R (0.26 ms) not much longer than that, an rv well above
  the winding's impedance is delayed feedback with a gain above 1.
- Fix:     rv stays below l / delay (dbrake0.l = conf0.l; the F3 uses its own
  period). If the current then can't be held (above 1.3 x the target for
  2 ms), the brake gives up and the outputs go off (gave_up): coasting is
  safe for the stage. In the suite only manutec_r15_1 with the F4's brake
  gives up.

## 2026-10-18  The brake's start as a short overshot the current
- Area:    `shared/vbrake.h`
- Status:  Fixed (simulated)
- Symptom: Up to twice the short-circuit current in the first ms of a
  dynamic brake (manutec 9 A, sr60_1 15 A for 5 / 11 A motors).
- Cause:   A sudden short has a transient of up to twice its steady current,
  and rv started at 0 and only rose once the current was over the target.
- Fix:     Start at rv = rn (pwm_volt / max_cur: about the target at full
  back-EMF) and relax towards the short while the current is below target.

## 2026-10-18  host build missed changes in shared/*.h
- Area:    `host/Makefile` (stmbl_host)
- Status:  Fixed
- Symptom: A change to shared/vbrake.h alone did not rebuild stmbl_host;
  tests ran the old code.
- Cause:   The stmbl_host rule depended on host/*.h and the sources, but not on
  the shared headers.
- Fix:     $(ROOT)/shared/*.h added to its prerequisites.

## 2026-10-18  The simulated F3 runs at 20 kHz, the real one at 15 kHz
- Area:    `host/hw/hv.c` (F3_PER_RT), `stm32f303/src/main.c` (hal_init 1/15000)
- Status:  Known
- Symptom: none.
- Cause:   The model steps the F3 current loop 4 times per 5 kHz rt cycle.
- Fix:     Keep in mind for rate-sensitive F3 code: the F3 brake's rv limit
  (l / 1.5 periods) is a little lower on the real F3.

## 2026-10-18  Simulated DC bus: rectified mains into the drive's own caps
- Area:    `host/hw/hv.c` (sim_supply, sim_mains, sim_cap, sim_chop_*), `host/sim_board.txt`
- Status:  Note
- Symptom: the old fixed 300 V supply soaked up any regeneration, so no
  over-voltage path was ever exercised.
- Cause:   model choice.
- Fix:     230 V 50 Hz through a diode bridge and 1 ohm into 540 uF, no
  supply caps; the F3 sees the bus through io.c's ~1.3 ms filter and trips
  at 410 V. A 47 ohm chopper at 345 / 335 V stands in for the planned supply
  card; without it the soak's manutec_r15_1 and sr8_0 and the spindle fail
  (regen pushes the bus past high_dc_volt, fault0 scales the current to 0,
  following error). Tests in `host/tests/bus/`. Not modelled: freewheel
  diodes charging the bus from back-EMF while the bridge is off.

## 2026-10-18  Without a chopper a hard stop overshoots the F3's 410 V
- Area:    DC bus, `shared/comps/fault.c` (max_dc_volt), supply card design
- Status:  Known
- Symptom: syn_spindle (829 J at speed) quick stop with no chopper: fault0
  trips HV_VOLT_ERROR at 380 V but the bus is at ~427 V when the bridge is
  off (`host/tests/bus/bus_regen_nochop.test`).
- Cause:   540 uF hold ~20 J between 323 and 410 V; braking at kilowatts
  the bus climbs ~40 V/ms, and the trip takes err_filter's 5 rt periods
  plus the F3's measurement filter.
- Fix:     hardware: a brake chopper (docs/emergency_stop.md). Idea for the
  firmware: limit regenerative torque only (fault0's dc_volt scale cuts
  motoring torque too, which doesn't lower the bus), or dissipate in the
  windings with d-axis current while the bus is high.

## 2026-10-18  dbrake gave up the current limit when the bus was high
- Area:    `shared/vbrake.h`
- Status:  Fixed
- Symptom: ebrake_syn_spindle_fb with the mains bus: 64 A against the 52 A
  limit.
- Cause:   above high_dc_volt the error was forced to -1 (towards the
  short) regardless of the current.
- Fix:     back off only while the current is below its target; if the bus
  still rises the F3 cuts off at 410 V and the motor coasts.
  `estop_bus_high.test` rewritten (it had checked the old give-up).

## 2026-10-18  Chopper and high_dc_volt below the +10 % mains peak
- Area:    `conf/template/conf.txt` (high_dc_volt 350, max_dc_volt 380), supply card
- Status:  Open
- Symptom: at 253 V mains (peak 356 V) the simulator's 345 V chopper burns
  ~460 W at standstill and the bus sits above high_dc_volt
  (`host/tests/bus/bus_mains_high.test`).
- Cause:   the template's limits are below 230 V +10 % rectified.
- Fix:     for the card: chopper ~375 / 365 V and the drives' high_dc_volt /
  max_dc_volt ~385 / 400 V (tested in bus_mains_high). Changing the template
  defaults would also apply to drives without a chopper; left to the user.

## 2026-10-18  ebrake suite: the spindle's quick stop rings on bench gains
- Area:    `host/tests/gen_ebrake_tests.py` (loop gains: the bench motor's)
- Status:  Open
- Symptom: ebrake_syn_spindle_link: the current swings 3 <-> 40 A for the
  whole stop (same with a stiff 300 V supply); with the mains bus that is
  80 V of bus swing. The checks pass (peaks below 52 A).
- Cause:   the generator doesn't use id_pid's gains; the soak's tuned gains
  (pos_bw 32, vel_d 4.1) settle in a few cycles.
- Fix:     idea: take the gains from the soak's id_pid result.

## 2026-10-18  fault0.last_fault doesn't keep an HV fault behind a link error
- Area:    `shared/comps/fault.c`
- Status:  Note
- Symptom: link lost, then the F3's over-voltage trip: fault0.fault and
  last_fault read CMD_ERROR afterwards; hv0.fault reads 0 once the F4 has
  disabled the F3 (io.c clears it).
- Cause:   the cmd_error filter rewrites the fault every cycle while the link
  is down.
- Fix:     tests read `hv0.sim_hv_fault` (kept). The stop logic is right
  (hv_fault ends the stop).

## 2026-10-18  Mains loss shows up as a following error
- Area:    `shared/comps/fault.c` (min_dc_volt 20 V)
- Status:  Note
- Symptom: mains gone at 188 rad/s and ~300 W: the bus falls ~2.5 V/ms; at
  ~190 V the burn-in motor can't hold speed; POS_ERROR, dynamic brake
  (`host/tests/bus/bus_mains_loss.test`).
- Cause:   no under-voltage stop above min_dc_volt.
- Fix:     fine as is (the dynamic brake needs no bus). Idea: start the quick
  stop on a falling bus while there is still voltage to brake with.

## 2026-10-18  LinuxCNC tests refuse to run as root
- Area:    `hwtest/burnin-sim` (make test-*), rtapi_app
- Status:  Workaround
- Symptom: make test-can fails with an empty linuxcnc.log.
- Cause:   rtapi_app: "Refusing to run as root without fallback UID"; with no
  tty linuxcnc sends its output to a temp file that it deletes.
- Fix:     run as the `lcnc` user: `chmod -R a+rX hwtest servoterm-cli;
  su lcnc -c 'cd .../hwtest/burnin-sim && make test-can'`.

## 2026-10-19  Probe phasing fails its check on a light rotor
- Area:    `shared/comps/fb_switch.c` (phase_mode 1), `conf/template/pid.txt`
- Status:  Fixed
- Symptom: merging emergency-braking, its generated suite enables each of
  the 35 motors of `motors.py` and phases with probe phasing (master's
  default since 2026-10-17). syn_servo_2kw (j 0.0012, f 0.9 Nm, 4 poles)
  at phase_cur 7.5 A: fault 17, phase_fail 2 (a check pulse moved the rotor
  the wrong way); 1 A and 4 A phased.
- Cause:   the same as "Probe phasing ~11 deg off with cur_ind" (below):
  the estimate was off, at a high current enough to fail the check. The
  bus and ebrake tests had also waited 1.5 s after enable, written for
  align phasing; probe phasing of the heavy rotors takes 2-4 s.
- Fix:     vel2.en = fb_switch0.state. Tests:
  `phasing_check_light_rotor.test`, `drive_phasing_cur_ind.test`. The bus
  tests and the ebrake and soak generators set a phasing current for the
  motor (25 % of max_ac_cur), wait 3 s and check `fault0.state == 1`.

## 2026-10-14  Encoder monitor (encmon) prototype
- Area:    `shared/comps/encmon.c`, `conf/template/encmon.txt`, fault code
           17 `FB_MON_ERROR` (`shared/common.h`, `fault.c` input
           `fb_mon_error`), sim fault injection in `host/hw/enc_fb.c`
           (`sim_freeze`, `sim_scale`, `sim_offset`); branch
           `claude/encoder-monitor`
- Status:  Note (prototype, sim only)
- Symptom: (design) An encoder that loses/gains counts or slips its
  coupling keeps the drive running with wrong position/commutation; the
  position loop cannot see it.
- Cause:   N/A.
- Fix:     encmon checks the dq voltage equation with the encoder's angle
  and speed. Lessons: use w differentiated from the encoder angle, not
  vel2.vel (the observer lags ~55 rad/s el in a 3000 rad/s^2 ramp: healthy
  ratio 0.30 -> 0.02), and rotate the back-EMF by delta = com_fb - hv0.pos
  (the current loop's frame). Bench motor at 100 rad/s: 2% counts lost ->
  trips in ~50 ms, 0.1 rad angle step in ~22 ms; frozen encoder: position
  error trips first. Floor: ~17 deg el angle error. Blind below min_bemf
  (5 V; bench motor ~21 rad/s). Model errors (r +40%, psi +-10%, l -50%)
  keep the healthy ratio <= 0.21 (trip 0.3). Soak (35 motors) never trips;
  longest time above 0.3 is 0.8 ms (syn_slow_lr, unramped velocity steps)
  vs trip_time 20 ms. Untested: hardware, out_rev = 1, field weakening.

## 2026-10-19  Encoder monitor against probe phasing: false residuals
- Area:    `shared/comps/encmon.c`, `conf/template/encmon.txt`
- Status:  Fixed
- Symptom: merging encoder-monitor into master (probe phasing default),
  `drive_encmon_ok` (healthy motor) peaked at a ratio of 0.99, then 0.56,
  against 0.1 expected and a 0.3 trip level.
- Cause:   1) `encmon0.en = fault0.en_out` checked while probing, when the
  field is turned away from the rotor on purpose. 2) Probe phasing left the
  commutation ~11 deg off on the bench motor in the sim (align: 0.3 deg)
  until the index; the jump to the absolute angle at the index then made
  a one-cycle speed spike in encmon's differentiated angle.
- Fix:     the template gates on `fault0.en_pid` (phased; not in the
  dynamic brake), `encmon0.com_src = fb_switch0.current_com_pos` (checks
  only on an absolute angle, 1..3), and 20 ms hold with the filters reset
  when the source changes. Test: `drive_encmon_ok.test`. The ~11 deg
  itself: "Probe phasing ~11 deg off with cur_ind" (fixed). Still: with no
  index or absolute feedback the monitor never checks (com_src stays 4);
  with an accurate probe that gate could be relaxed.

## 2026-10-19  Simulated encoder: summed rounding moved count edges
- Area:    `host/hw/enc_fb.c` (sim)
- Status:  Fixed
- Symptom: after merging encoder-monitor, `stepper.test`'s acceleration
  span 520 against < 400.
- Cause:   encoder-monitor's fault injection summed the angle every cycle
  (`mod(angle + d * scale)`); float rounding shifted count edges.
- Fix:     faults kept as an offset to the shaft angle, exact without
  one. Test: `stepper.test`.

## 2026-10-19  In-band update silently not applied (staging header layout)
- Area:    `shared/fwstage.c/.h` (fwup, bootloader)
- Status:  Fixed
- Symptom: on the bench, `make update` of the integration build staged and
  "applied" (CRC right, `fw ok reset`), the drive reset in ~4 s and ran the
  old application. Three times. The first update, from v318, had worked.
- Cause:   the brdstepper branch (G4: 8-byte units) moved the pending
  header to 24 bytes with the state at 16 for every flash. The drive's
  bootloader (v312) reads the old 16-byte one, found nothing pending and
  erased the staging area. Every drive with an older bootloader would have
  lost in-band updates once it ran this application.
- Fix:     4-byte units keep the 16-byte layout (state at 12); only 8-byte
  units use 24. Test: `test_bootloader` "F4 pending mark in the layout of
  the bootloaders in the field". Recovered the bench drive with
  `make ssburn` (the loader writes the application directly).

## 2026-10-19  Phasing suite: one align check move at 0.40 mm; a non-text console byte
- Area:    `hwtest/phasing` on v0.9.18-343 (emergency braking merged)
- Status:  Note
- Symptom: 1) align (the old method, compared only) at 4.4 mm: check move
  error 0.40 mm (limit 0.3; all others <= 0.156 mm), no fault. Not seen
  again in 16 positions 0..4.5 mm (32/32) or on master. 2) the first run
  stopped on a 0x80 byte in a USB console answer (UnicodeDecodeError);
  not seen in the two runs after.
- Cause:   not known. 1) perhaps the index found during the check move
  (the angle jumps from align's estimate to the absolute one).
- Fix:     `phasing.py` logs non-text console bytes ("console: bytes that
  are not text") instead of stopping. Watch both.

## 2026-10-19  Probe phasing ~11 deg off with cur_ind
- Area:    `conf/template/pid.txt` (vel2), `shared/comps/fb_switch.c`
- Status:  Fixed
- Symptom: in the sim, probe phasing on the bench motor ended 11.4..12.0
  deg off with conf0.cur_ind = 1 from every start position (0.6 deg with
  cur_ind = 0); the encoder monitor saw it as a bad encoder.
- Cause:   vel2 (hv0.pos, hv0.vel from com_fb) followed the probe's field
  turns between pulses: up to ~94 rad/s with the rotor still, ~5 rad/s left
  when the next pulse started. cur_ind feeds that speed forward (uq +=
  vel * psi): up to 0.15 A of q current between pulses against a 0.125 A
  pulse, -0.04 A during it, so every pulse pushed ~17 deg off its angle,
  always in the turn's direction.
- Fix:     vel2.en = fb_switch0.state (0 while phasing or disabled): the
  angle passes straight through, the speed is 0. `fault0.en_pid` was tried
  first: id_pid runs without the pid, and the soak got worse. Test:
  `drive_phasing_cur_ind.test` (com_fb 1.6965 against 1.5 +- 0.035 before).
  The bench drive runs cur_ind 0, so its phasing was not affected;
  configs with cur_ind 1 were. Not yet run on hardware.

## 2026-10-19  Host soak: four motors failed since probe phasing became default
- Area:    `host/tests/gen_soak_tests.py`
- Status:  Fixed
- Symptom: `make -C host soak` on master: fanuc_a06b and weiler_z (id_pid
  did not finish, position error), sr8_0 and syn_slow_lr (following
  error); not noticed when probe phasing became the default (2026-10-17).
- Cause:   the profile started 1.5 s after enable; probe phasing of the
  heavy rotors takes longer, at the bench drive's phase_cur (1 A) up to ~4 s.
- Fix:     phase_cur at 25 % of the motor's current (id_pid too), 3 s,
  `fault0.state[0] == 1` checked. Soak 381/385 (4 known).

## 2026-10-19  Align phasing refused at its dead point (phasing suite)
- Area:    `shared/comps/fb_switch.c` (phase_mode 0), `hwtest/phasing`
- Status:  Known
- Symptom: phasing suite on v0.9.18-345, align at 0.55 mm: fault 17,
  phase_fail 2, swing 0.003 mm. The same position passed in other runs.
- Cause:   align pulls the rotor onto the field; started with the field
  ~180 deg from the rotor's d axis there is no torque, the rotor stays and
  align takes a 180 deg wrong angle. The check after phasing sees the
  rotor go the wrong way and refuses: what it is there for. Probe
  phasing (the default) has no dead point.
- Fix:     `phasing.py` counts an align refusal with phase_fail 2 and less
  than `--dead-swing` (0.01 mm) movement as "ok (refused)", like the
  brake-held cases.

## 2026-10-19  7C81 "sserialx8" firmware: smart-serial only on P7
- Area:    Mesa 7C81 FPGA firmware (bench card)
- Status:  Note
- Symptom: the user's new build (sserialx8_latest.bit, TopGCSPIHostMot2,
  6slx9tqg144, 2026/10/19 17:19) wrote and verified, and readhmid showed 1
  SSerial with 8 channels, all on P7 (DB25: RX0-3 P7-01..04, TX0-3
  P7-05..08, RX4-7 P7-09..15, TX4-7 P7-17..23, TXEn7 P7-25 only). P5/P6
  (the RJ45 ports with the on-board RS-422 parts, where the drive is
  cabled) are unassigned; no StepGen, QCount or PWM.
- Cause:   that firmware's pin file.
- Fix:     not testable on the bench as wired (needs RS-422 transceivers
  on P7, or channels 0/1 on P5/P6 as in 7c81_5abobx2d). The card is back
  on 7c81_5abobx2d.bit (verified, readhmid identical to before; LinuxCNC
  link test ok). mesaflash cannot back up a 7C81's flash; restore by
  writing the bitfile. Files: /home/cnc/stmbl-firmware/mesa-7c81-20261019-1742

## 2026-10-20  Emergency braking on hardware; test notes
- Area:    `hwtest/suite` ebrake phase, `src/comps/hv.c` (drop_link)
- Status:  Note
- Symptom: results in `docs/emergency_stop.md` "On hardware" (all four
  causes at 50/150/300 mm/s pass; 300 mm/s: 1.46 / 1.49 / 0.55 / 0.75 mm).
  Getting there:
  1) a scope trigger on `fault0.en` never fired on machine off; the
     drive's own `fault0.state` does (fall through 0.5; faults rise
     through 2.5).
  2) `vel1.vel` goes to 0 when the dynamic brake starts (en_fb off): the
     test measures from `enc_fb0.pos`, unwrapped.
  3) link loss by `halcmd stop`: the card's watchdog bit and hostmot2
     stopped the port ("too many errors"); the machine did not come back
     on. `sserial.port-0.run = 0` drops the link the same way for the
     drive and LinuxCNC recovers.
  4) after the port restarts LinuxCNC once reported "Exceeded POSITIVE
     soft limit (1000)" (drive disabled then: a junk position read, no
     motion); the test then re-homes.
  5) with the F3 link dropped the F4 reports the HV timeout, LinuxCNC
     switches off: the drive goes to state 0, so that case triggers on
     `hv0.drop_link`.
  6) the 0x80 console byte again (`fault0.state = 1.00\x80000`, USB, while
     the scope was set up): the suite logs such bytes now
     (`console_bad_bytes`). Open: where it comes from.
- Fix:     see above; the phase is the regression test for the braking.

## 2026-10-20  An input linked to an input reads a stale value until relink
- Area:    `shared/hal.c` (PIN() reads source->value, one level), console
- Status:  Known (procedure)
- Symptom: on the bench, encmon loaded at runtime (`stop`, `link encmon`,
  `start`) tripped at once (fault 18, ratio up to 2.2); its residual rotated
  at the electrical frequency. A scope channel on `encmon0.pos` recorded 0,
  and a scope trigger on `fault0.en` never fired.
- Cause:   `encmon0.com = hv0.pos` links to hv0.pos, itself an input
  (linked to dbrake0.pos_out): PIN() follows one link, so encmon read
  hv0.pos's own stale value. `relink` flattens such chains; the boot does
  it after loadconf, the host tests do it, my runtime load did not. Scope
  channels and triggers linked to inputs have the same problem.
- Fix:     load at runtime with `stop`, `link X`, `relink`, `start`; link
  scope channels/triggers to outputs (or relink after). With relink the
  monitor's angle input is dbrake0.pos_out.

## 2026-10-20  Encoder monitor: the real F3's frame leads hv0.pos (0.12 ms)
- Area:    `shared/comps/encmon.c`, `conf/template/encmon.txt`
- Status:  Fixed (Open: the q residual)
- Symptom: relinked, the monitor's ratio sat at 0.24 (max 0.275, trip 0.3)
  above 250 rad/s on the bench motor: ud -43 V where the model expected
  ~-10 V at 300 rad/s.
- Cause:   the F3 reports ud/uq/id/iq in a frame ahead of hv0.pos (it
  extrapolates the angle between packets, its readings come a packet
  late). The simulated F3 reports in hv0.pos's frame: the sim never showed
  it.
- Fix:     `encmon0.delay` (template 0.12 ms): delta += w * delay. Bench,
  speed above 250 rad/s: delay 0 ratio 0.24 (max 0.275), 0.12 ms 0.10
  (max 0.14), 0.20 ms 0.10 but err_d +6 V (over). A first offline fit said
  0.32 ms; it ignored the lead already in the angle chain and over-turned
  (err_d +10 V). The sim's encmon tests and soak set delay = 0.
  `max_ratio` is the wrong margin measure: one sample at the instant the
  monitor turns on (bemf at min_bemf, 5 V) reached 0.27-0.30; a trip needs
  20 ms above thres (`max_timer`, 0 in every bench run). Open: err_q -6.7 V
  (~10 % of the back-EMF) at speed: dead-time loss or psi a little high.
  Regression: the hardware soak with encmon loaded (soak.py records
  encmon_max_ratio / encmon_max_timer_s).

## 2026-10-21  LinuxCNC 2.9.10 and hm2_spix on the bench
- Area:    Pi 4 + Mesa 7C81 (sserial_p5p6_x8 firmware), `hwtest/burnin/stmbl.ini`
- Status:  Note
- Symptom: upgraded 2.9.1 -> 2.9.10 (apt, linuxcnc.org; 2.9.1 is gone from
  the repo, the upgrade is one-way). sserialterm and stmbl_sim rebuilt.
  hm2_rpspi on 2.9.10: full suite 33/33, drive rt max 165 us (as on 2.9.1).
  hm2_spix:
  - spiclk_rate=50000 refused ("outside acceptable range (7..50000 kHz)"),
    hostmot2 does not load, LinuxCNC stops (errors only in
    ~/linuxcnc_debug.txt).
  - 41666 for both: "MISO input is bit-shifted by one bit. SPI read clock
    frequency probably too high", no board.
  - 41666 write / 31250 read and 35714 work.
  - Pi side, steady state (tmax cleared, 10 s, two runs each): servo thread
    67-72 us (max 175-192) at 35.7 MHz against hm2_rpspi 74-76 us (max
    190-270) at 31.25 MHz; hm2 write 24 against 28 us, read 34 against 36.
- Cause:   card/cabling limit on reads; hm2_spix's queueing gains ~5-10 %
  on a Pi 4.
- Fix:     DRIVER = hm2_spix, DRIVER_PARAMS = spiclk_rate=35714
  spiclk_rate_rd=31250 (one step below each limit, as its manual advises).
  Test: hwtest/suite "Pi side" timing test (host_* measurements).

## 2026-10-21  Align phasing: the rotor drifts when align lets go (current offset)
- Area:    `stm32f303/src/comps/io.c` (current offsets), `shared/cur_offset.h`
- Status:  Fixed
- Symptom: after LinuxCNC 2.9.10 / hm2_spix, the phasing suite's align
  cases failed at most positions: swing 0.3-0.7 mm, check move error up to
  0.8 mm, some fault 17 (check the wrong way). Probe and brake cases fine.
- Cause:   not LinuxCNC, hm2_spix, the Mesa firmware or the drive firmware
  (A/B of each). A capture of align's hand-over to its check: with zero
  current commanded the bare motor (nothing coupled) ran 0.425 mm (15 deg)
  and stopped. The F3 calibrates its current offsets once at HV power-up;
  with the bridge off it read ~0.09 A (id -0.08, iq +0.05): commanding 0 A
  then drives a real 0.09 A DC, a fixed field the frictionless rotor rolls
  to. Probe phasing never holds and releases at 0 A. Drift grows with
  time/temperature (worse after a 2.7 h soak). `--index-jump` shows
  align's angle itself is fine (-8..+13 deg).
- Fix:     the F3 trims its offsets while the bridge is off (after 0.1 s,
  tau 1 s, readings above 0.5 A ignored): `shared/cur_offset.h`,
  `host/tests/test_cur_offset.c`. Also the align check starts at
  phase_cur / 8 and grows (drive_phasing_align_gentle.test).
  Bench, v0.9.18-356: offset reading with the bridge off 0.09 -> ~0.01 A;
  phasing suite 36/36 (align swing <= 0.018 mm, move error <= 0.115 mm).

## 2026-10-21  Preview: the gcode module segfaults on a T word without LinuxCNC running
- Area:    `webui/mill/server/preview.py` (LinuxCNC 2.9 `gcode.parse`)
- Status:  Known
- Symptom: `gcode.parse` of a program with `T3` (or `M6 T3`) crashes the
  Python process (SIGSEGV) when LinuxCNC isn't running; without T words it works.
- Cause:   since 2.9 the interpreter reads tool data from LinuxCNC's tool
  data shared memory, not from the canon's `get_tool`.
- Fix:     preview only while LinuxCNC runs (millweb always does). Unit tests
  of the preview avoid T words; the live test covers them.

## 2026-10-21  Preview canon: external length units 1.0 on an mm machine; tool numbers from pockets
- Area:    `webui/mill/server/preview.py`
- Status:  Fixed
- Symptom: the preview came out 25.4x too large and offset; the tool change
  named tool 2 for T3.
- Cause:   `get_external_length_units` must return stat.linear_units (1.0
  for mm), as rs274's StatMixin does: the canon works in inches either way.
  `change_tool` gets the tool table row ("pocket", from 1), not the T number.
- Fix:     1.0; the backend passes the tool table's row order.

## 2026-10-21  Probing from a remote console: probe trips and probe travel
- Area:    `webui/mill/server/machine.py` (cmd_probe, cmd_tool_measure), `webui/mill/test/sim/mill.hal`
- Status:  Fixed
- Symptom: (1) "Probe tripped during non-probe move" ended a program; (2)
  "Probe move would exceed Z's negative limit": the tool setter never touched;
  (3) a probe result of 0 right after the move.
- Cause:   (1) the simulated probe tripped whenever the tool was below the
  stock top, cutting included; a real probe isn't in the spindle then, and
  LinuxCNC aborts a move the probe trips in. (2) LinuxCNC refuses a G38 whose
  end is beyond the soft limit, even if it would trip before. (3)
  stat.probed_position can lag the interpreter going idle.
- Fix:     the sim's probe trips only during probe moves (motion-type 5) and
  on the tool tip (joint Z less motion.tooloffset.z); millweb shortens the
  travel to what the soft limit leaves, and waits up to 1 s for the result.

## 2026-10-21  millweb: an MDI move reports run "mdi", not "run"
- Area:    `webui/mill/server/machine.py` (status), clients
- Status:  Note
- Symptom: a client that waited for run != "run" after MDI went on while the
  machine still moved.
- Fix:     wait for interp "idle" (the live test does); run is "mdi" during MDI.

## 2026-10-21  LinuxCNC: "machine off" reads back as STATE_ESTOP_RESET
- Area:    `webui/mill/server/machine.py` (cmd_power)
- Status:  Fixed
- Symptom: switching the machine off answered "LinuxCNC didn't switch the
  machine off", though it was off.
- Cause:   after `state(STATE_OFF)` stat.task_state reads STATE_ESTOP_RESET
  (2), never STATE_OFF (3); millweb waited for STATE_OFF.
- Fix:     off means `task_state != STATE_ON`; the fake LinuxCNC now models it.

## 2026-10-21  `T0 M6 G43` keeps the previous tool's length offset
- Area:    `webui/mill/server/machine.py` (cmd_tool_load)
- Status:  Fixed
- Symptom: after unloading (T0), the DRO still subtracted the old tool's length.
- Cause:   with tool 0 in the spindle LinuxCNC leaves G43's offset as it was.
- Fix:     `T0 M6 G49` for an empty spindle.

## 2026-10-21  Probing: motion stops past the trip point
- Area:    `webui/mill/server/machine.py` (cmd_probe)
- Status:  Fixed
- Symptom: touch plate set G54 Z 25 µm low; the retract ended 25 µm short.
- Cause:   at F300 the axis stops a little after the probe trips (the
  stop ramp and a servo period); G10 L20 and the relative retract worked from
  where it stopped.
- Fix:     both from stat.probed_position: G10 L2 with the trip point, the
  retract by clearance + (trip − stop). The setter already used the trip point.

## 2026-10-21  millweb: E-STOP and Stop waited behind long commands
- Area:    `webui/mill/server/millweb.py`, `machine.py`
- Status:  Fixed
- Symptom: during a tool measurement (~30 s) a browser's E-STOP or Stop got
  no answer until it finished; after Stop the measurement went on moving.
- Cause:   every command ran in one worker thread; sequences only waited for
  the interpreter to go idle, which an abort also does.
- Fix:     E-STOP, Stop and jog stop run in their own thread on their own
  `linuxcnc.command()`; a stop counter ends any sequence (`mdi(..., since=)`
  returns "stopped"). Unit and backend tests check both.

## 2026-10-21  Console (live): multi-point moves refused after the first line
- Area:    `webui/mill/js/live.js` (moveTo)
- Status:  Fixed
- Symptom: Go to zero / Park on the machine: "a program or MDI is running".
- Cause:   each point went as its own MDI without waiting for the one before.
- Fix:     `mdi` takes `wait` (reply when done); moveTo waits per point and
  checks the travel first, as the simulation does.

## 2026-10-21  Console (live): the Dynamics page stopped the render loop
- Area:    `webui/mill/js/app.js` (renderUi, frame)
- Status:  Fixed
- Symptom: opening Dynamics on a live machine froze the DRO and the 3D view.
- Cause:   live mode has no power estimate (pTot null); `pTot.toFixed` threw
  inside requestAnimationFrame's callback, which then never asked again.
- Fix:     guard pTot; frame() catches and logs a render error and keeps going.

## 2026-10-21  Tests: loading a HAL component twice aborts LinuxCNC silently
- Area:    `webui/mill/test/backend_suite.py`, `harness.py`
- Status:  Note
- Symptom: a test profile's LinuxCNC exited at once with an empty log.
- Cause:   the extra HAL lines loaded `and2`, which mill.hal already loads;
  the linuxcnc script's own log file is deleted on exit.
- Fix:     another component (`or2`). To see why, run `linuxcnc` by hand in
  the kept directory (`--keep`).

## 2026-10-21  millweb: a program aborted by an error reports "done"
- Area:    `webui/mill/server/machine.py` (status), `millweb.py`
- Status:  Open
- Symptom: run-from-line onto an arc ("Radius to end of arc differs") showed
  DONE and the event "Program finished".
- Cause:   run is "done" when the interpreter goes idle after running in auto;
  stat has no flag for an abort by error, and errors arrive on the slower
  error channel.
- Fix:     not yet; the error itself is in the log as a fault.

## 2026-10-21  Tests: a 7 MB text over the WebSocket is over 8 MB as JSON
- Area:    `webui/mill/test/backend_suite.py`
- Status:  Note
- Symptom: a "too large" upload test got no reply.
- Cause:   newlines double in JSON; the frame passed the 8 MB limit and the
  server closed the connection (as designed).
- Fix:     the test sends 7 MB without escapes, and checks the close separately.

## 2026-10-21  millweb: a big program's preview stopped LinuxCNC
- Area:    `webui/mill/server/preview.py`, `millweb.py`
- Status:  Fixed
- Symptom: loading a 300 000-line adaptive program (arcs) ended millweb, and
  LinuxCNC with it (millweb is its display).
- Cause:   past 400 000 segments the canon's check_abort() said stop;
  `gcode.parse` then raises **KeyboardInterrupt** ("Load aborted"), which is
  not an Exception: it left the worker thread and stopped the event loop.
- Fix:     the preview runs in a child process (`preview.py` reading a JSON
  request); check_abort only enforces `PREVIEW_TIMEOUT`, and that
  KeyboardInterrupt is caught as "truncated". A crash in the interpreter now
  costs a preview, not the machine.

## 2026-10-21  millweb: big previews stalled the server for seconds
- Area:    `webui/mill/server/millweb.py`, `preview.py`, `js/live.js`, `js/app.js`
- Status:  Fixed
- Symptom: 20 000 G83 holes: 380 000 segments, a 26 MB message, pings
  unanswered for 5.2 s, 300 MB RSS; the poll loop awaited the preview, so the
  status stopped meanwhile; previews of one file ran twice (get, then load);
  the listing stopped at line 50 000.
- Cause:   the interpreter's Python canon holds the GIL; the whole path went
  out as JSON lists of 10 numbers, encoded on the event loop.
- Fix:     child process; the drawn path merges neighbouring moves past
  `PREVIEW_SEGS` (100 000) while stats (travel, lengths, time, tools) cover
  every move; 7 numbers per segment chained from the last; the message is
  assembled as text; a cache; the load's preview in the background; the
  listing in windows (`program_lines`, an index of every 1000th line).
  A million lines: under 8 MB, pings under 0.5 s (make test-stress).

## 2026-10-21  The preview child segfaults on a T word without stat()
- Area:    `webui/mill/server/preview.py` (main)
- Status:  Fixed
- Symptom: every preview in the child process died with SIGSEGV (exit -11)
  in LinuxCNC's tooldata library.
- Cause:   as in the entry on the gcode module and T words: the tool data's
  shared memory is mapped by the `linuxcnc` module's stat().poll() (creating
  the stat isn't enough: tested); the fresh child had never polled (millweb's
  own process polls 30 times a second).
- Fix:     the child creates a linuxcnc.stat() and polls it once before parsing.

## 2026-10-21  Tests: `pkill -f PATTERN` kills the shell that runs it
- Area:    test tooling
- Status:  Note
- Symptom: the command running `pkill -f stress_suite.py` exited 144 and the
  edit after it never ran.
- Cause:   the pattern is in that shell's own command line.
- Fix:     `pkill -f "[s]tress_suite"`, or kill by pid.

## 2026-10-21  LinuxCNC: feed override above MAX_FEED_OVERRIDE is ignored, silently
- Area:    `webui/mill/server/machine.py` (cmd_override), `js/live.js`, `test/sim/mill.ini`
- Status:  Fixed
- Symptom: at 200 % feed override a program of short moves ran at exactly
  its F: 3000 mm/min, 71 lines/s, the same as at 100 %; stat.feedrate read 2.0.
- Cause:   milltask clamps the override to `[DISPLAY] MAX_FEED_OVERRIDE`
  (default 1.0) but stat reports the value commanded; the console's slider
  went to 150 %.
- Fix:     millweb reads MAX_FEED_OVERRIDE / MAX_SPINDLE_OVERRIDE /
  MIN_SPINDLE_OVERRIDE, clamps to them and sends them in hello; the page sets
  its sliders' ranges from them. test/sim allows 200 %: 6000 mm/min, 135 lines/s.

## 2026-10-21  Console: a long program never showed (Math.min(...array))
- Area:    `webui/mill/js/app.js` (plan)
- Status:  Fixed
- Symptom: with a 62 000-segment path the page stayed on "—", 0 lines;
  "RangeError: Maximum call stack size exceeded".
- Cause:   the extents were `Math.min(...xs)` over every segment's ends:
  spreading ~125 000 arguments overflows the stack.
- Fix:     a loop.

## 2026-10-21  Console: recolouring the whole path every frame while running
- Area:    `webui/mill/js/app.js` (colorPath), `js/live.js` (step)
- Status:  Fixed
- Symptom: a running program with a long path made the page sluggish.
- Cause:   the "done" boundary moves every frame, and each move recoloured
  and re-uploaded every segment (after a linear search); live step searched
  the segments from the start each frame.
- Fix:     a binary search for the boundary, only the segments between the
  old and new boundary recoloured and uploaded (updateRange); step resumes
  from the last segment. ~3 ms of script a frame with 62 000 segments.
  Frames per second in the test container (software WebGL, 4 shared cores)
  stay ~5 at 1600x1000 with LinuxCNC running, 11 with nothing loaded: the
  rasteriser, not the program.

## 2026-10-21  millweb: loading the same file again kept the old preview
- Area:    `webui/mill/server/millweb.py` (op_program_load)
- Status:  Fixed
- Symptom: a program edited on disk and loaded again showed its old path.
- Cause:   previews were sent only when LinuxCNC's file name changed.
- Fix:     every load sends its preview (the cache makes an unchanged file cheap).

## 2026-10-21  LinuxCNC: status without the work offset after a fast start
- Area:    `webui/mill/server/machine.py` (resync_offsets), `millweb.py`, `js/live.js`
- Status:  Workaround
- Symptom: `make test-live` failed "the DRO reaches X10 Y20 Z5" every time,
  run directly it passed: the DRO showed machine coordinates (X450 for G54 X10).
- Cause:   when commands come within a second or so of LinuxCNC starting
  (the scenario starts the moment millweb's port opens), stat can stay at
  g5x_index 0 (not a valid system) with offsets 0, though the interpreter
  uses G54 = 440 (the move lands right). A fresh linuxcnc.stat() in another
  process reads the same: every display would be wrong. A move or "G54"
  doesn't republish it; selecting another system does. 5 of 6 fast starts
  with node's bin first in PATH (it shifts the start-up timing), 0 of 6 with
  1 s to settle.
- Fix:     millweb sees g5x_index 0 while on, and once homed and idle (and
  before any MDI) selects another system and then the startup one (param
  5220), logging it; `st.wcs_ok` false meanwhile, and the page's DRO says
  "G5x?". Repaired within 1.5 s of homing in every case tried. Root cause in
  LinuxCNC's task start-up not chased further.

## 2026-10-22  webui/mill: test/sim's program was never committed (*.ngc ignored)
- Area:    `.gitignore` (`*.ngc`), `webui/mill/.gitignore`, `webui/mill/test/sim/nc_files/`
- Status:  Fixed
- Symptom: in a fresh clone of claude/mill-webui, three suites failed: no
  `bracket-op1.ngc` in test/sim/nc_files (the directory wasn't in the branch).
- Cause:   the root .gitignore ignores `*.ngc`; `git add -A` skipped the file
  silently, and every run here used the working tree's copy.
- Fix:     `!test/sim/nc_files/*.ngc` in webui/mill/.gitignore; the program
  committed. Check new test data with `git status --ignored`.

## 2026-10-22  Console (simulation): a slow frame stepped over M1
- Area:    `webui/mill/js/app.js` (tick)
- Status:  Fixed
- Symptom: "M1 optional stop holds" failed 2 runs in 4 once the 3D view
  drew more; the simulated program ran through its M1.
- Cause:   M3, M5, M8, M9 and M1 were applied only for the segment a frame
  landed on (tool changes for every one passed). A frame step longer than
  an M-code's 50 ms segment jumped over it: frame-rate dependent, so a slow
  tablet would skip an M1 too.
- Fix:     every segment passed in the frame is applied; an M1 stops the
  program at its line whatever the step. Tests that jump the program clock
  past M1 now switch it off first.

## 2026-10-22  Suites on the target board: installed LinuxCNC, RAM, gcode present
- Area:    `webui/mill/test/harness.py`, `stress_suite.py`, `server/tests/test_millweb.py`
- Status:  Fixed
- Symptom: (board report) the harness always sourced $LINUXCNC/scripts/rip-
  environment and the stress suite looked for $LINUXCNC/nc_files/3D_Chips.ngc,
  neither of which an installed LinuxCNC has; a unit test needed the gcode
  module absent; the stress suite read the million-line file in one go.
- Fix:     run-in-place tree only when it has rip-environment, else the
  installed linuxcnc on PATH; 3D_Chips.ngc from the tree, the package's
  ncfiles or ~/linuxcnc/nc_files, else that case is skipped; the unit test
  accepts both (with gcode it checks the parsed program, which then needed
  its M2); the listing check reads lines with islice.

## 2026-10-22  File page: a long folder ran under the next panel
- Area:    `webui/mill/index.html` (.files, .page-pane > .panel)
- Status:  Fixed
- Symptom: with ~9 programs, clicks on the lower rows went to the Preflight
  panel's heading (Playwright: "<h2> ... intercepts pointer events").
- Cause:   page panels are flex items that shrink; the list overflowed its
  panel and lay under the next one.
- Fix:     page panels don't shrink (the page scrolls); the list scrolls inside
  itself past ~half the screen. The live GUI suite checks a folder of 14.

## 2026-10-22  Remote test runs: a board keeps its state between runs
- Area:    `webui/mill/test/gui/live_suite.js`, `wsclient.js`
- Status:  Note
- Symptom: a second remote run of the live GUI suite failed: an upload asked
  "Replace?", and the DRO was off by a tool length.
- Cause:   the harness starts every local run afresh; a served board keeps its
  files and LinuxCNC its loaded tool.
- Fix:     cases delete their own leftovers first; the baseline unloads the
  tool. Also found: an upload's file-list broadcast can arrive before its
  reply, so the page now selects the upload itself.

## 2026-10-22  The first page on a Pi took 16 s; the live suite's first case failed
- Area:    `webui/mill/index.html` (loading screen), `js/live.js` (boot), `test/gui/runner.js`, `live_suite.js`
- Status:  Fixed
- Symptom: (board report) "connects" failed every time: its first page
  needed 16.4 s to show LIVE with the machine on, against a 15 s limit; a
  second page took 3.5 s. millweb answered a connection in 10-20 ms and the
  page's 750 KB came in 0.6 s: the time was Chromium's first start on the Pi.
- Fix:     the suites warm the browser with one page before the first case
  (its time printed), and give a page 30 s. The console shows a loading
  screen until its first frame (what it is doing; which file failed if a
  script didn't load). The page also waited only 2.5 s for a machine before
  falling back to the simulation, which a cold browser could miss: 6 s now,
  and if the machine answers after the fallback the page reloads once into it.
- Found:   the loading screen's first version caught resource errors too: offline
  (no Google Fonts) it marked itself failed and stayed over a console that had
  started. Only scripts count now, and the first drawn frame always removes it.
- Also:    "flood on" in the live suite failed now and then: it read the
  page's button the moment the suite's own connection saw flood on; the page
  hears it over its own connection a moment later. It waits for the page now.

## 2026-10-22  Debug page scope: a killed sampler hung all of HAL
- Area:    webui/mill (millweb scope, server/sampler.py)
- Status:  Fixed
- Symptom: after a few scope start/stops, millweb stopped answering (page
  loads timed out), `halcmd` hung even under `timeout`, and LinuxCNC didn't
  shut down. Needed kill -9 of rtapi_app/linuxcncsvr and `ipcrm` of the
  lcnc shared memory.
- Cause:   millweb stopped the sampler with SIGKILL. `hal.get_value` holds
  HAL's mutex in shared memory; a process killed inside it never releases
  it, and every HAL user then spins on it. The killed process's HAL
  component also stays registered.
- Fix:     the sampler takes SIGTERM as a flag (the get in progress finishes),
  leaves its loop and calls `comp.exit()`; millweb sends SIGTERM and waits
  3 s, killing only as a last resort (logged). The backend suite starts and
  stops an 8-channel 2 kHz scope 30 times, then checks HAL answers and no
  `millweb-scope-*` component is left. The same applies to any HAL user:
  never SIGKILL one that may be inside a HAL call (millweb's own `halcmd`
  calls are killed only after a 10 s timeout).
- Also:    the sampler's frame header had a "t" (time) that the relay's
  {"t": "scope"} overwrote; it is "t0" now.

## 2026-10-22  Drives tab: a drive's fault is gone before its card asks
- Area:    webui/mill (server/drives.py)
- Status:  Note
- Symptom: a position-error fault on the simulated drive never showed as
  SOFT FAULT on the card: it read DISABLED, with last_fault set.
- Cause:   the drive faults, LinuxCNC sees amp-fault and drops enable at
  once, and the drive goes SOFT_FAULT -> DISABLED within a servo period or
  two. millweb asks the card's values one at a time over the ~1 kB/s
  console (a full card every ~2 s), so it rarely catches the fault state.
- Fix:     the drive prints "ERROR: Fault n: text" on the fault. millweb
  reads that line, logs it, and keeps it as the card's "last fault" with
  its time. The polled fault0.fault/state still show a fault that stays.
- Also:    millweb holds the drive's pty for good (a pty nobody reads drops
  the drive's output), so servoterm-cli can't share it; the card's Detach
  lets go of it for a while. A pin read is a prefix match on the drive
  ("fault0.en" prints five pins): millweb asks full names and parses every
  "name [<= source] = value" line it sees, whoever asked.

## 2026-10-22  Tablets: double-tap zoom, text selection, squeezed panels
- Area:    webui/mill/index.html (CSS), js/app.js, test/gui/tablet_suite.js
- Status:  Fixed (iPad Safari itself not tested here: no WebKit)
- Symptom: (iPad report) a quick second tap zoomed the page; taps on some
  buttons selected text. The tablet survey also found: held sideways
  (1080x746) the Program and MDI panels squeezed to 72 px each, Preflight
  under MDI's Send; the scope's mode buttons squeezed to 2 px high; the
  header on two rows with E-STOP alone on the second; upright, the header
  (and its E-STOP) scrolled out of sight; 26-64 controls per page under
  30 px.
- Cause:   no touch-action (Safari double-tap zoom applies to buttons too);
  text selectable everywhere; grid/flex items with min-height 0 inside a
  fixed-height page shrink instead of letting the page scroll.
- Fix:     `* { touch-action: manipulation }`, `user-select: none` on the
  body (text kept in G-code, inputs, logs, the drive console), no
  contextmenu on the jog pad; `.lower` min-height auto and the Debug tabs
  `flex: none` in one column; a one-row header at 961-1440 px; a floating
  E-STOP when the header's is out of sight; larger targets under
  `(pointer: coarse)`. tablet_suite.js checks it at 12 sizes; the same
  suite run on the previous version fails on every page.
- Note:    Chromium's iPad emulation doesn't do Safari's double-tap zoom,
  so the suite checks the CSS that prevents it, not the zoom itself.

## 2026-10-23  millweb-supervisor: LinuxCNC's output, restarts, a refused config
- Area:    webui/mill/server/supervisor.py
- Status:  Note
- Symptom: logs/linuxcnc.log held only the supervisor's own lines; neither
  LinuxCNC's nor millweb's output.
- Cause:   the `linuxcnc` script sends its output to /tmp/linuxcnc.print.*
  and .debug.* when stdout isn't a terminal, and deletes them at exit
  (on an error it copies them to ~/linuxcnc_*.txt).
- Fix:     the supervisor runs linuxcnc on a pty and copies what comes out
  into the log (DISPLAY unset: no X error window either).
- Also:    a restart is millweb quitting with run/request = restart (LinuxCNC
  follows its display); each start gets a fresh millweb, so nothing
  reattaches to a new HAL or NML. Before quitting millweb stops its scope
  samplers (else their HAL components hold up LinuxCNC's exit). A config
  that never reached "running" isn't retried (its error doesn't go away);
  the error shown is the first HAL file line from the log
  ("custom.hal:1: Pin 'nosuch.pin' does not exist"), not the script's
  generic "terminated with an error". A quick restart (~2 s) can bring the
  page back to the new millweb without passing the supervisor: the
  supervisor's state is in millweb's hello and pushed on change.

## 2026-10-23  webui/mill/bench: a 1 mm following error tripped X at enable
- Area:    webui/mill/server/millweb.py, webui/mill/bench (phasing_ferror.hal, mill.hal)
- Status:  Fixed
- Symptom: Switching the bench mill on, X jerked (the drive autophasing)
  and LinuxCNC stopped with "joint 0 following error" (highmark 1.17 mm).
- Cause:   The larger limit while the drive autophases (PHASING_FERROR 2 mm,
  hwtest/burnin's phasing_ferror.hal) is a POSTGUI_HALFILE: it links the
  ini.0.* pins LinuxCNC makes after the HALFILEs. AXIS loads those files;
  millweb, as the display, didn't, so ini.0.ferror stayed 1 mm. Loaded
  by hand, its `loadrt and2` then failed: under uspace a module loads
  once, and mill.hal already loads and2 for the probe.
- Fix:     millweb runs [HAL] POSTGUI_HALFILE (.tcl through haltcl) and
  POSTGUI_HALCMD as AXIS does, after it starts, and reports each in the
  event log (a failure as an error). The bench loads both and2 instances
  in mill.hal. Test: test_millweb.PostGui. On the bench: ini.0.ferror 2
  until X is homed and enabled 1.5 s, then 1.

## 2026-10-23  Drives with older firmware faulted; HV and LV firmware could differ unseen
- Area:    shared/version_number.h, src/comps/hv.c, host/hw/hv.c, shared/commands.c, tools/stmblconf.py, webui/mill (driveconf.py)
- Status:  Fixed (the mechanism; not yet run on hardware)
- Symptom: (bench report) fatal faults on drives that didn't have the latest
  firmware; nothing said which firmware a drive ran, and `about` printed the
  HV image the F4 carries, not what the HV board runs.
- Cause:   one product version (0.9.18) for every build; no check between
  firmware, HV board, config and console.
- Fix:     STMBL_FW_VERSION (1), in both images; the HV board reports its own
  in the state rotation (an older one: a rotation without the word = 0) and
  the drive faults HV_VERSION_ERROR on a mismatch (hv0.fw_check = 0 to
  allow); `version` command; configs carry #stmbl_conf_version; invertible
  conf/patches with tools/stmblconf.py; the console shows versions, refuses
  machine on with another firmware, and backs up / patches / restores
  configs over the drive's console (docs/firmware_versions.md).
- Note:    version_info_t's product_name sits at byte 152 of the struct
  (0x188 + 152 in an image), fw_magic at 196, fw_version at 200.

## 2026-10-23  hm2_spix: a cold start read the card bit-shifted at 31.25 MHz
- Area:    `hwtest/burnin/stmbl.ini` [HOSTMOT2] DRIVER_PARAMS (Pi 4 + 7C81)
- Status:  Workaround
- Symptom: after a power-up, LinuxCNC with the burn-in config failed:
  "hm2_spix: SPI0/CE0: MISO input is bit-shifted by one bit. SPI read clock
  frequency probably too high", "Invalid cookie", no board. The same 35.7 /
  31.25 MHz had worked for days.
- Cause:   the read margin at 31.25 MHz is thin (reads failed at 41.7);
  a cold board or supply shifts it. Not pinned down.
- Fix:     25 MHz both ways (`spiclk_rate=25000 spiclk_rate_rd=25000`), also
  in webui/mill/bench. The Pi-side timing test (hwtest/suite) shows the cost.

## 2026-10-23  Index homing again: the index reported at once, without moving
- Area:    `shared/comps/idx_home.c`
- Status:  Fixed
- Symptom: On the bench mill (webui/mill/bench) homing X a second time
  "homed" it where it stood: index-enable dropped 50 ms after it was set,
  the joint never crept to the index (the true index was 3 mm away).
- Cause:   idx_home finds the index as fb_abs crossing between quadrants 1
  and 4, comparing each sample with lastq. A new request compared its
  first sample with the lastq of the request before, which stopped just
  past the index (quadrant 1 or 4): standing anywhere in the other of the
  two, that was a crossing. Also: waitabs (an index requested before the
  drive had seen one) was never cleared, so it would fire every later
  request at once.
- Fix:     A new request starts lastq at its own first sample; waitabs is
  cleared when it fires or the request goes away. Tests:
  host/tests/index_rehome.test (fails before: found after 3 periods),
  index_rehome_creep.test.

## 2026-10-14  --sim file ignored after a comment line
- Area:    `host/drive.c` (drive_boot, --sim)
- Status:  Fixed
- Symptom: A `--sim` file starting with a `#` comment had no effect at all.
- Cause:   The file was passed to the console as one string; the comment
  stripper cut everything from the first `#` to the end, i.e. every line.
- Fix:     Parse the --sim text line by line, stripping comments per line.

## 2026-10-14  Linear scale with periodic reference marks breaks commutation
- Area:    `src/comps/enc_fb.c` (index latch), linear motors
- Status:  Known
- Symptom: Linear axis (60 mm electrical period) on a scale with a reference
  mark every 20 mm: absolute commutation from the first mark is right, then
  the axis loses force and trips POS_ERROR after the next mark (sim:
  `host/tests/linear_periodic_marks.test`).
- Cause:   enc_fb re-latches `absoffset` on every index pulse while
  `en_index` is set; only marks a whole electrical period apart land at the
  angle `conf0.mot_fb_offset` was measured for, the others are +-120 deg off.
- Fix:     Use a single (selectable) reference mark, e.g. the RGH22 reference
  actuator, or marks at a multiple of the electrical period. A firmware option
  to latch only the first index would also cover it.

## 2026-10-14  Sim: encoder drifted from the true position over long travel
- Area:    `host/hw/hv.c` (PMSM integrator)
- Status:  Fixed
- Symptom: Linear axis round trip to -485 mm and back: encoder at 0, carriage
  (`sim_abs_pos`) at +0.06 mm; reference marks moved against the counts.
- Cause:   `sim_pos` (what enc_fb counts) was a wrapped float sum at 80 kHz,
  `sim_abs_pos` a separate double sum; float rounding drifted between them.
- Fix:     `sim_pos` is now derived from the double position every step.

## 2026-10-14  rlpsij wanders on a limited stroke
- Area:    `shared/comps/rlpsij.c` (states 3-5)
- Status:  Fixed
- Symptom: Linear axis (60 mm period): the id moved the carriage 0..+208 mm,
  all one way; started near an end it would hit the stop.
- Cause:   State 4 always starts driving +, and its coasts are long on a low
  friction axis (~95 mm from 0.6 m/s); state 5 steps + first.
- Fix:     `rlpsij0.max_travel` (rad, 0 = off): segments head back past half
  of it, a coast heading away brakes, state 5 runs towards the start, abort
  beyond it. 100 mm limit: -39..+59 mm used, same results.

## 2026-10-14  No acceleration feedforward with LinuxCNC over sserial
- Area:    `conf/template/sserial.txt`, `conf/template/pid.txt`
- Status:  Known
- Symptom: Linear axis at 10 m/s^2: following error ~0.4 mm with bench gains
  even though j is exact; `pid0.ff_torque_cmd` holds only friction/damping.
- Cause:   sserial.txt sets `vel0.en = 0`; `pid0.acc_ext_cmd = vel0.acc` is
  then 0, so j * acc comes from the feedback loops. Enabling vel0 helps
  little (0.37 -> 0.30 mm): its acc is pos_error * w^2 of 1 kHz steps.
- Fix:     Open. Higher cur_bw/vel_bw (id_pid) gets it under 0.17 mm in sim. A
  proper fix is an acc from the commanded velocity (vel_int) or from LinuxCNC.


## 2026-10-17  Baldor linear motors: phase colours depend on the drive
- Area:    `docs/baldor_linear.md` (Baldor LMCF / LMBL, MN1800 cables)
- Status:  Note
- Symptom: (documentation) the same AY1763A00 cable lists two phase
  colourings: LinDrive/MintDrive (U red, V white, W black) and "trap"
  drives (U black, V red, W white).
- Cause:   Baldor matched the phase order to the Hall order of each drive.
- Fix:     On stmbl, find the phase order by scoping the back-EMF against
  Hall 1/2/3, not from the colours (docs/baldor_linear.md, "Bring-up
  checks").

## 2026-10-18  enc_fb: input filter set before the timer clock (fast scales)
- Area:    `src/comps/enc_fb.c` hw_init (F4, FB0 quadrature on TIM4 for v4.0)
- Status:  Fixed (compiles for the F4; not yet run on a drive)
- Symptom: none seen; found by reading the code. Relevant for fast linear
  scales: 1 µm at 4–5 m/s is 4–5 M counts/s.
- Cause:   Three problems:
  - TIM_ICInit (ICFilter = 0xF) ran before
    RCC_APB1PeriphClockCmd(FB0_ENC_TIM_RCC), so its writes were lost
    unless res.c had already enabled TIM4. The inputs ran unfiltered.
  - `TIM_Channel_1 | TIM_Channel_2` is TIM_Channel_2 (Channel_1 is 0), so
    TIM_ICInit only ever reached B.
  - Its BothEdge polarity sets CC2NP, which TIM_EncoderInterfaceConfig
    leaves set. Encoder mode must not use that.
  Just moving the clock enable would have applied a 3 µs filter to B
  only (0xF: fDTS/32, N = 8: about 0.65 m/s at 1 µm), in both-edges mode.
- Fix:     Enable the clock first and drop TIM_ICInit. After
  TIM_EncoderInterfaceConfig, write IC1F/IC2F in CCMR1 from the new pin
  `enc_fb0.input_filter` (set at load; default 3 = 8 samples at 84 MHz,
  ~0.1 µs; 0 = off). The counting direction (B inverted) is unchanged.
  Still to check on a drive: counts against distance at speed, and the
  direction.

## 2026-10-18  No emergency braking: every fault coasts the motor
- Area:    `shared/comps/fault.c`, F3 `stm32f303/src/comps/io.c` / `ls.c`
- Status:  Fixed (by "No emergency braking: every fault coasted the motor"
  above: qstop, dbrake, the F3 braking on its own; the claude/linear-motor
  branch's note, merged after)
- Symptom: (code review, for linear axes at speed) a fault or a lost link
  leaves a moving axis to coast into its end stop.
- Cause:   Every fault (CMD_ERROR after about 5 rt cycles of lost
  smart-serial/CAN, a feedback error, over-voltage, ...) goes to
  SOFT_FAULT. That sets en_out = 0, and the F3 clears HV_EN: all switches
  off. The F3 does the same if the F4's packets stop (ls.c, after 5
  missed). mot_brake drops (the holding brake engages, if one is fitted;
  linear motors usually have none). Regen while decelerating can only
  clamp current (high_dc_volt) or trip HV_VOLT_ERROR. fault0.dc_brake is
  computed but used nowhere, and the F3's BRK output (io0.brk, with
  brk_present detection) is not linked by any template.
- Fix:     Ideas: a controlled quick stop on CMD_ERROR while the feedback is
  good; dynamic braking (all low sides on) when control is lost but the
  power stage works; a chopper on BRK driven by dc_brake; and, for a dead
  drive, an external normally-closed contactor shorting the phases through
  resistors, plus shock absorbers at the ends.

## 2026-10-26  Linear axis: id_pid tunes lower on master
- Area:    `shared/comps/ids.c` (id_pid), host simulator, `host/tests/gen_linear_soak.py`
- Status:  Open
- Symptom: Merging claude/linear-motor into master: id_pid on the simulated
  linear axis (examples/linear_axis.conf) now ends at pos_bw 20, vel_bw 77,
  vel_d 1.75; on the branch it reached pos_bw 101, vel_bw 1000, vel_d 1. With
  master's gains the linear soak's following error is 0.33 rad (3 mm) against
  a 0.021 limit; with the branch's gains it passes 12/12 on master.
- Cause:   Not found. ids.c is the same on both; the first scored cycle
  already costs more than kt x the warm-up's, so vel_bw is cut at once
  (100 x kd). Master's plant and loop differ since the branch: probe
  autophasing (phase_mode 1), vel2.en = fb_switch0.state, qstop / dbrake in
  pid.txt, the simulated motor's coulomb friction hold, the mains-fed bus
  (sim_supply 0 changes nothing). No linear motor to compare on hardware.
- Fix:     gen_linear_soak.py uses the branch's gains (--tune runs id_pid).
  The linear tests wait 3 s for probe phasing (it takes ~2 s here).

## 2026-10-14  uf (V/f) template: slip from |i|, stale angle, voltage derating
- Area:    `conf/template/uf.txt`, `shared/comps/uf2.c` (comp `uf`),
           `conf/template/sserial_uf.txt`, `conf/asyc_uf_3kw.txt`
- Status:  Open (uf unchanged; acvf avoids all of these)
- Symptom: On the simulated 100 W induction motor: +1.1% speed at no load,
  -32% at rated load (50 Hz), stall at 25 Hz with half load, then the
  rotor driven backwards and a motor overtemperature fault.
- Cause:   Slip compensation scales with |i|, which counts the magnetizing
  current as load and has no resistive-drop boost. hv0.vel is not set, so
  between 5 kHz packets the F3 holds a stale angle. uf0.scale =
  fault0.scale scales the voltage: thermal derating collapses the flux, a
  hot motor cannot restart. sserial_uf reports the command back as
  vel_fb and no pos_fb. asyc_uf_3kw.txt sets ramp0.max_speed, which does
  not exist (ramp0.max_vel), and never ramp0.en.
- Fix:     New acvf (see "acvf / idacim"). Fixing uf in place would change
  existing machines; left as is.

## 2026-10-14  acvf / idacim: induction motor V/f and autotune
- Area:    `shared/comps/acvf.c`, `shared/comps/idacim.c`, templates acvf,
           sserial_acvf, id_acim; sim `hv0.sim_type = 1`; branch
           `claude/acim-conveyor`
- Status:  Note (sim only)
- Symptom: (design notes) Found while building it on the sim:
- Cause:   (1) Slip compensation is positive feedback: filtered at 20 Hz it
  hunts above ~100 rad/s (5 Hz now). (2) r * id compensation hunts on the
  larger motors (370 W: 17, 750 W: 79 rad/s peak to peak) where plain V/f
  is stable or marginal: active damping (torque high-pass on the frequency,
  damp 0.5..4) stops it. (3) At zero frequency u = r * id holds any dc
  current forever: faded in only above 3 * u_boost. (4) idacim's rotor
  step: the current takes ~20 ms to settle, so a fit that assumes constant
  current read tau_r +19%; the fit now uses the measured current.
  (5) Without cur_bw (uf-derived templates leave it 0) current mode gives
  no voltage: id_acim sets hv0.cur_bw.
- Fix:     4 motors (100 W 4p .. 750 W 2p): autotune rs 0.5%, rr/lm/tau_r
  ~3%, leakage ~6% (sigma*ls +5%: the rotor flux partly follows the square
  wave); speed within 1% with the autotuned values, travel within 1%.
  Untested: hardware, regenerative overvoltage on fast stops, field
  weakening, the ARM build.

## 2026-10-14  Test infra: float sim position, HAL query prefixes, link echoes
- Area:    `host/hw/hv.c` (sim_abs_pos), `host/tests/run_tests.py`
- Status:  Fixed / Note
- Symptom: The belt travel check failed by 2% only late in a run; queries
  showed "wrong" values in index-based checks.
- Cause:   sim_abs_pos summed in float: near 2000 rad one ulp is 2.4e-4
  rad against ~1.8e-3 rad per 12.5 us step, a biased rounding of ~7% per
  add. A console query prints every pin with that prefix (acvf0.vel also
  prints vel_cmd, vel_n, vel_sync), and the boot's link echo "OK sink <=
  source = v" is parsed as a value of sink, shifting [k] indices.
- Fix:     sim_abs_pos accumulates in double. Index linked pins from the
  end ([-1]); avoid pin names that prefix others (acvf: blocked,
  block_time, jtimer).

## 2026-10-26  acvf: the current limit never acted under master's F3 current clamp
- Area:    `shared/comps/acvf.c` (induction V/f), F3 `curpid.c` voltage mode, host `hw/hv.c`
- Status:  Fixed (simulated; no induction motor on the bench)
- Symptom: Merging claude/acim-conveyor into master, acim_100w_4p_speed: a
  belt jammed with 4x rated friction stalled, but acvf0.blocked (sserial
  in2) never came: acvf0.lim stayed 0, the frequency kept rising (vel_sync
  115 rad/s, u_cmd 178 V) with the rotor at 0.
- Cause:   acvf pulls the frequency back only while the current is above
  max_cur. Since the branch was made the F3's current loop in voltage mode
  (curpid.c, and the simulator's stand-in) scales its voltage down above
  max_cur itself, so the current sits at max_cur and never above it: the
  V/f limit, and with it the blocked-belt detection, never engaged. The
  same on a real drive.
- Fix:     acvf0.lim_share (0.9): the limit acts at 0.9 x max_cur x scale,
  below the F3's clamp. Test: acim_100w_4p_speed.test (blocked == 1 at the
  jam; fails without it). The induction model now uses the simulator's
  mech_step (friction, brake, end stops) and a stiff sim_udc bus.

## 2026-10-15  stmbl_arm hung in its first servo call after a struct change
- Area:    `host/arm/lcnc/Makefile`, `host/lcnc/stmbl_sim_api.h`
- Status:  Fixed
- Symptom: After master's `power` field came in, every arm LinuxCNC config
  failed with "USRMOT: ERROR: command timeout". A bare halrun showed the
  servo thread's time stuck at 0: stmbl-arm.0 never returned.
- Cause:   `stmbl_sim_pd_t` grew a field. armcore.o and stmbl_arm_rt.o did
  not depend on stmbl_sim_api.h, so an incremental build kept the old
  layout in them while libstmbl_drive.so had the new one.
- Fix:     Both now depend on stmbl_sim_api.h. After a header change in
  host/lcnc, `make clean` is the safe way.

## 2026-10-18  vis3d: offscreen GL here, and what core GL leaves out
- Area:    `linuxcnc/vis3d` (vis3d_render, tests)
- Status:  Note
- Symptom: Mesa's surfaceless EGL platform offered no EGLConfig at all, so
  eglCreateContext failed; PyQt5's xcb plugin wouldn't load ("could not
  load the Qt platform plugin xcb even though it was found"); the TCP trail
  drawn as GL_LINE_STRIP was a hair-thin line.
- Cause:   surfaceless contexts need EGL_KHR_no_config_context; the PyQt5
  wheel's xcb plugin wants libxcb-icccm4, -image0, -keysyms1,
  -render-util0, -xinerama0, -xkb1 and libxkbcommon-x11-0; core profiles
  have no wide lines (glLineWidth > 1).
- Fix:     create the context with EGL_NO_CONFIG_KHR and render into an
  FBO; install those packages for `make qt-check`; draw the trail as a
  ribbon facing the camera.

## 2026-10-18  armguard clearance is mm; clearance-stop is not a limit
- Area:    `linuxcnc/armguard` pins, `linuxcnc/arm6hmi`, `linuxcnc/vis3d/qtvcp/vis3d_widget.py`
- Status:  Fixed
- Symptom: the first ARM-6 screen showed "clearance 33797 mm" and a wrong guard
  state.
- Cause:   two mistakes in the screen:
  - it read `.clearance` as metres, but armguard gives mm;
  - it used `.clearance-stop` as the limit, but that pin is the clearance
    along the stop path. The limit is `prevent MM` in the cell file.
- Fix:     the screen and the widget take `armguard.0.state` (non-zero:
  stopped, `.reason` 1 collision / 2 protective stop) plus `.clearance` in mm
  against the cell's `prevent` (parsed with its includes; INI `PREVENT_MM`
  overrides it). NEAR is shown below twice the limit.

## 2026-10-18  QtVCP joint jog on genserkins: warning but it works
- Area:    QtVCP `Action.DO_JOG`, `linuxcnc/arm6hmi`
- Status:  Known
- Symptom: joint jogging logs "Joint jogging not supported for non-identity
  kinematics".
- Cause:   QtVCP warns for any non-identity kinematics. The jog is still sent
  in joint mode (teleop off) and moves the joint.
- Fix:     none needed; arm6hmi's self-test jogs J1 +10 deg through it.

## 2026-10-18  LinuxCNC stat.joint has max_ferror, not ferror_limit
- Area:    `linuxcnc/arm6hmi/arm6_handler.py`
- Status:  Fixed
- Symptom: the screen's 100 ms refresh silently stopped (nothing updated past
  the first joint).
- Cause:   `stat.joint[N]["ferror_limit"]` doesn't exist in 2.9 (the keys are
  `ferror_current`, `ferror_highmark`, `max_ferror`, `min_ferror`). A QTimer
  slot that raises dies quietly in QtVCP.
- Fix:     use `max_ferror`. `_update` now wraps the refresh in try/except and
  logs the traceback once.

## 2026-10-18  Incremental jog cancelled by the button release
- Area:    `linuxcnc/arm6hmi/arm6_handler.py` (jog rows)
- Status:  Fixed
- Symptom: an incremental jog (e.g. 10 deg) moved only a fraction of a degree.
- Cause:   the release handler sent a jog stop, which also aborts an
  incremental jog in progress.
- Fix:     on release, stop only in continuous mode.

## 2026-10-18  QtVCP in the cloud image needs PyQt5 for python3.12
- Area:    `hwtest/arcmate-sim` `make hmi` / `test-hmi`, cloud session
- Status:  Workaround
- Symptom: `qtvcp` fails to import PyQt5 (LinuxCNC's modules are python3.12;
  Ubuntu's python3-pyqt5 doesn't match it). Then the xcb platform plugin
  fails to load.
- Cause:   `linuxcnc_restore.sh` installs no Qt. Now: `LCNC_QT=1
  hwtest/linuxcnc_restore.sh` installs both (2026-11-15).
- Fix:     install by hand:
  - `python3.12 -m pip install --break-system-packages PyQt5 QScintilla PyOpenGL`
  - `apt-get install xvfb libxcb-icccm4 libxcb-image0 libxcb-keysyms1 libxcb-randr0 libxcb-render-util0 libxcb-shape0 libxcb-xinerama0 libxcb-xkb1 libxkbcommon-x11-0`

  Idea: add both to the restore script.

## 2026-10-19  A HAL pin sits on one signal: postgui nets join the existing one
- Area:    `linuxcnc/arm6hmi/arm6_changer_postgui.hal`, `hwtest/arcmate-sim/changer.hal`
- Status:  Fixed
- Symptom: with the tool changer config LinuxCNC quit while starting the
  screen, showing only its error dialog (show_errors.tcl). `test-hmi` hung
  until its timeout with an empty log.
- Cause:   `net arm6-tool armtool.0.mounted => arm6.vis3d.tool` in the postgui
  file: `changer.hal` already has `armtool.0.mounted` on the signal
  `tool-mounted` ("Pin ... was already linked"). The message is only in
  /tmp/linuxcnc.debug.*, which is deleted when the dialog closes.
- Fix:     `net tool-mounted => arm6.vis3d.tool`. To read such errors, cat
  /tmp/linuxcnc.print.* and /tmp/linuxcnc.debug.* while the dialog is up.

## 2026-10-19  Checking a world jog right after a joint jog: use the commanded position
- Area:    `linuxcnc/arm6hmi/arm6_selftest.py` (jog pad)
- Status:  Fixed
- Symptom: X -10 mm from the jog pad measured -9.905 mm, now and then (the
  step timed out).
- Cause:   the start X came from `actual_position` right after a J2 +10 deg
  jog. The simulated arm's feedback was still settling, and a J2 move
  changes X a lot. The jog itself was exact.
- Fix:     wait 0.6 s after the joint jog, then check the world jog on
  `stat.position` (commanded): -10.000 mm.

## 2026-10-19  Long status labels set the window's minimum width
- Area:    `linuxcnc/arm6hmi` (subtitle, events, footer)
- Status:  Fixed
- Symptom: the screen grew to 1836 px, then 2490 px wide (wider than the
  1600 px Xvfb screen). The subtitle showed armkins' whole
  `model=... tools=...` line.
- Cause:   a QLabel's minimum width is its text's width.
- Fix:     `setMinimumWidth(40)` on the status labels, so they are clipped
  rather than widening the window. The subtitle shows only the kinematics
  module. (`QSizePolicy.Ignored` instead squeezed them to nothing next to a
  stretch.) Now 1448 px.


## 2026-10-14  --sim file ignored after a comment line
- Area:    `host/drive.c` (drive_boot, --sim)
- Status:  Fixed
- Symptom: A `--sim` file starting with a `#` comment had no effect at all.
- Cause:   The file was passed to the console as one string; the comment
  stripper cut everything from the first `#` to the end, i.e. every line.
- Fix:     Parse the --sim text line by line, stripping comments per line.

## 2026-10-14  Linear scale with periodic reference marks breaks commutation
- Area:    `src/comps/enc_fb.c` (index latch), linear motors
- Status:  Known
- Symptom: Linear axis (60 mm electrical period) on a scale with a reference
  mark every 20 mm: absolute commutation from the first mark is right, then
  the axis loses force and trips POS_ERROR after the next mark (sim:
  `host/tests/linear_periodic_marks.test`).
- Cause:   enc_fb re-latches `absoffset` on every index pulse while
  `en_index` is set; only marks a whole electrical period apart land at the
  angle `conf0.mot_fb_offset` was measured for, the others are +-120 deg off.
- Fix:     Use a single (selectable) reference mark, e.g. the RGH22 reference
  actuator, or marks at a multiple of the electrical period. A firmware option
  to latch only the first index would also cover it.

## 2026-10-14  Sim: encoder drifted from the true position over long travel
- Area:    `host/hw/hv.c` (PMSM integrator)
- Status:  Fixed
- Symptom: Linear axis round trip to -485 mm and back: encoder at 0, carriage
  (`sim_abs_pos`) at +0.06 mm; reference marks moved against the counts.
- Cause:   `sim_pos` (what enc_fb counts) was a wrapped float sum at 80 kHz,
  `sim_abs_pos` a separate double sum; float rounding drifted between them.
- Fix:     `sim_pos` is now derived from the double position every step.

## 2026-10-14  rlpsij wanders on a limited stroke
- Area:    `shared/comps/rlpsij.c` (states 3-5)
- Status:  Fixed
- Symptom: Linear axis (60 mm period): the id moved the carriage 0..+208 mm,
  all one way; started near an end it would hit the stop.
- Cause:   State 4 always starts driving +, and its coasts are long on a low
  friction axis (~95 mm from 0.6 m/s); state 5 steps + first.
- Fix:     `rlpsij0.max_travel` (rad, 0 = off): segments head back past half
  of it, a coast heading away brakes, state 5 runs towards the start, abort
  beyond it. 100 mm limit: -39..+59 mm used, same results.

## 2026-10-14  No acceleration feedforward with LinuxCNC over sserial
- Area:    `conf/template/sserial.txt`, `conf/template/pid.txt`
- Status:  Known
- Symptom: Linear axis at 10 m/s^2: following error ~0.4 mm with bench gains
  even though j is exact; `pid0.ff_torque_cmd` holds only friction/damping.
- Cause:   sserial.txt sets `vel0.en = 0`; `pid0.acc_ext_cmd = vel0.acc` is
  then 0, so j * acc comes from the feedback loops. Enabling vel0 helps
  little (0.37 -> 0.30 mm): its acc is pos_error * w^2 of 1 kHz steps.
- Fix:     Open. Higher cur_bw/vel_bw (id_pid) gets it under 0.17 mm in sim. A
  proper fix is an acc from the commanded velocity (vel_int) or from LinuxCNC.


## 2026-10-17  Baldor linear motors: phase colours depend on the drive
- Area:    `docs/baldor_linear.md` (Baldor LMCF / LMBL, MN1800 cables)
- Status:  Note
- Symptom: (documentation) the same AY1763A00 cable lists two phase
  colourings: LinDrive/MintDrive (U red, V white, W black) and "trap"
  drives (U black, V red, W white).
- Cause:   Baldor matched the phase order to the Hall order of each drive.
- Fix:     On stmbl, find the phase order by scoping the back-EMF against
  Hall 1/2/3, not from the colours (docs/baldor_linear.md, "Bring-up
  checks").

## 2026-10-18  enc_fb: input filter set before the timer clock (fast scales)
- Area:    `src/comps/enc_fb.c` hw_init (F4, FB0 quadrature on TIM4 for v4.0)
- Status:  Fixed (compiles for the F4; not yet run on a drive)
- Symptom: none seen; found by reading the code. Relevant for fast linear
  scales: 1 µm at 4–5 m/s is 4–5 M counts/s.
- Cause:   Three problems:
  - TIM_ICInit (ICFilter = 0xF) ran before
    RCC_APB1PeriphClockCmd(FB0_ENC_TIM_RCC), so its writes were lost
    unless res.c had already enabled TIM4. The inputs ran unfiltered.
  - `TIM_Channel_1 | TIM_Channel_2` is TIM_Channel_2 (Channel_1 is 0), so
    TIM_ICInit only ever reached B.
  - Its BothEdge polarity sets CC2NP, which TIM_EncoderInterfaceConfig
    leaves set. Encoder mode must not use that.
  Just moving the clock enable would have applied a 3 µs filter to B
  only (0xF: fDTS/32, N = 8: about 0.65 m/s at 1 µm), in both-edges mode.
- Fix:     Enable the clock first and drop TIM_ICInit. After
  TIM_EncoderInterfaceConfig, write IC1F/IC2F in CCMR1 from the new pin
  `enc_fb0.input_filter` (set at load; default 3 = 8 samples at 84 MHz,
  ~0.1 µs; 0 = off). The counting direction (B inverted) is unchanged.
  Still to check on a drive: counts against distance at speed, and the
  direction.

## 2026-10-18  No emergency braking: every fault coasts the motor
- Area:    `shared/comps/fault.c`, F3 `stm32f303/src/comps/io.c` / `ls.c`
- Status:  Known
- Symptom: (code review, for linear axes at speed) a fault or a lost link
  leaves a moving axis to coast into its end stop.
- Cause:   Every fault (CMD_ERROR after about 5 rt cycles of lost
  smart-serial/CAN, a feedback error, over-voltage, ...) goes to
  SOFT_FAULT. That sets en_out = 0, and the F3 clears HV_EN: all switches
  off. The F3 does the same if the F4's packets stop (ls.c, after 5
  missed). mot_brake drops (the holding brake engages, if one is fitted;
  linear motors usually have none). Regen while decelerating can only
  clamp current (high_dc_volt) or trip HV_VOLT_ERROR. fault0.dc_brake is
  computed but used nowhere, and the F3's BRK output (io0.brk, with
  brk_present detection) is not linked by any template.
- Fix:     Ideas: a controlled quick stop on CMD_ERROR while the feedback is
  good; dynamic braking (all low sides on) when control is lost but the
  power stage works; a chopper on BRK driven by dc_brake; and, for a dead
  drive, an external normally-closed contactor shorting the phases through
  resistors, plus shock absorbers at the ends.

## 2026-10-20  Linear motors: conf0.j must be the whole moving mass
- Area:    drive config (`conf0.j`, `vel1` observer), `host/portal/machine/*.conf`
- Status:  Fixed (portal configs); Known for any linear-motor config
- Symptom: on the simulated portal the axes rang at 15-25 Hz while moving,
  with up to 2 mm of following error. Raising pos_bw above about 40 made it
  a limit cycle. Holding position was quiet.
- Cause:   `vel1.j = conf0.j`: the velocity observer predicts acceleration
  from torque / conf0.j. With j = the coil (1.5 kg on X) and the load in
  j_sys, it expects 8 x too much acceleration; its velocity lags and
  overshoots (23.6 vs 25.9 rad/s seen). On a rotary motor j is the rotor
  and the load hangs on a coupling; a linear motor's coil is the load.
- Fix:     j = the whole moving mass (as rotary: m (p/2pi)^2), j_sys = 0.
  Cruise error dropped from about 5 to 0.4 um rms, and stable gains went up
  to pos_bw 150 / vel_bw 1000 on a rigid load.

## 2026-10-20  A loop that rings in motion can hold quietly (friction damps it)
- Area:    servo tuning, `host/portal`
- Status:  Note
- Symptom: gains with a 20 Hz limit cycle in motion held position within
  2 um at standstill.
- Cause:   the guides' Coulomb friction acts as very heavy damping around
  zero speed; in motion it is a constant force and damps nothing.
- Fix:     judge tuning with the axis moving (constant speed and after
  acceleration steps), not on a held position.

## 2026-10-20  No acceleration feedforward over smart-serial by default
- Area:    `conf/template/sserial.txt` (`vel0.en = 0`)
- Status:  Known
- Symptom: following error during acceleration of a/(pos_bw vel_bw)
  (1.2 mm at 0.9 g, pos_bw 25, vel_bw 300).
- Cause:   pid0.acc_ext_cmd comes from vel0 (the derivative of the
  command), which the sserial template disables.
- Fix:     `vel0.en = 1` in the config gives it (the portal's configs do).
  It is filtered (vel0.lp 50 Hz) and helps about 25 %; feedforward of the
  planner's own acceleration would help more.

## 2026-10-20  Gantry: racking limits the Y gains
- Area:    `host/portal` (Y1/Y2 as separate drives)
- Status:  Known
- Symptom: Y gains above vel_bw 300 / pos_bw 60 made the bridge oscillate
  in yaw (0.6-1.3 mrad); without the guides' yaw stiffness it ran away.
- Cause:   each Y drive is tuned for its 21 kg share of the bridge. In the
  racking mode a motor moves only the bridge's yaw inertia over (L/2)^2,
  about 5 kg: the same gains are 4 x too high there.
- Fix:     tune Y for the racking mode, or a cross-coupled gantry loop
  (mean and difference of Y1/Y2 controlled separately).

## 2026-10-20  sampler.0.enable defaults to on: halsampler records from startup
- Area:    `hwtest/portal-sim/portal.hal`
- Status:  Fixed
- Symptom: the benchmark's samples started at LinuxCNC's start: 500 mm of
  "following error" (command 0 before homing) and a program time that
  included the startup.
- Cause:   `sampler.N.enable` is true when loaded.
- Fix:     `setp sampler.0.enable 0` in the HAL file; portal_run.py sets it
  while a program runs. Also: axis.x.pos-cmd read 0 here, so the HAL file
  records joint.N.motor-pos-cmd (trivkins, absolute scales: the same).

## 2026-10-20  Headless linuxcnc: its output goes to /tmp/linuxcnc.print.*
- Area:    LinuxCNC's `scripts/linuxcnc`, `hwtest/portal-sim/bench.py`
- Status:  Note
- Symptom: `linuxcnc portal.ini > log` exited 255 with an empty log.
- Cause:   without a terminal the script redirects itself into
  /tmp/linuxcnc.print.* / linuxcnc.debug.* and deletes them at exit. On an
  error without X it copies them to ~/linuxcnc_print.txt and
  ~/linuxcnc_debug.txt (here: a pin already on a signal in portal.hal).
- Fix:     read ~/linuxcnc_debug.txt after a failed headless start.

## 2026-10-20  Acceleration leads: which way each one points
- Area:    `host/portal/pcomp.c` (command conditioning)
- Status:  Note
- Symptom: two of the three leads made the path worse at first (a circle
  shrank further: -401 instead of -236 um).
- Cause:   sign. A smoothing filter, and a servo that lags under
  acceleration, behave like an average along the path: they end up
  displaced towards the acceleration (inside a curve), s = x + s2/2 a. The
  head's lag is inertial: it bends against the acceleration.
- Fix:     out = s + a (1/w^2 - tau2 - s2/2). Leads also need a smooth
  acceleration: on LinuxCNC's stepping acceleration (even after a ZV
  shaper) they jump the command by K da (0.5 mm) and double the current;
  a moving average after the shaper turns the steps into ramps.

## 2026-10-20  halsampler stopped mid-line: numpy.loadtxt rejects the whole file
- Area:    `hwtest/portal-sim/bench.py`
- Status:  Fixed
- Symptom: every run but the first per LinuxCNC session scored "no samples".
- Cause:   portal_run.py terminates halsampler, which leaves a partial last
  line; loadtxt raises, and the analysis read that as an empty file.
- Fix:     keep only rows with all the columns.

## 2026-10-20  A command filter between motion and the drives: three traps
- Area:    `linuxcnc/pcomp` (any component that changes the command after motion)
- Status:  Fixed
- Symptom: LinuxCNC with pcomp: amplifier faults at machine on; following
  error aborts out of rapids, even at 0.25 g (1.1 mm, proportional to v).
- Cause:   three, one after the other:
  1. Wind-up. With the drives off, motion makes its command follow the
     feedback. pcomp hands back fb + (in - out), and through the filter's
     delay that loop integrates; at startup (absolute scales: 0 -> 500 mm)
     it wound up.
  2. Stale velocity. A backward difference of the output is half a servo
     period late: v dt/2 of drive lag (0.8 mm at 1.6 m/s).
  3. Feedback pairing. pcomp reads the drives' feedback before they run (it
     shows where they got to with pcomp's previous output), and motion
     compares it with this period's command. fb + (in - out) of the same
     period, or of the period before, both leave v dt (1 mm at 1 m/s).
- Fix:     1. enable = the amplifiers' enable; restart at standstill.
  2. the shaped path's central difference (one period back) + the lead's
  rate. 3. fb_out = fb + (in now - out the period before).
  The servo lag constant tau2 had to be recalibrated after 2 (1.45e-5 ->
  2.15e-5 s^2): the stale velocity had been part of it.

## 2026-10-21  Velocity observer lags under acceleration (2 d a / w); vel_bw ceiling 556
- Area:    `shared/comps/vel.c` (vel1: pid0.vel_fb), every drive
- Status:  Workaround (opt-in `vel1.bc = 1`; default unchanged)
- Symptom: the portal and the linear axis held a position error
  proportional to acceleration that tuning couldn't remove; acceleration
  feedforward made circles worse; vel_bw above about 550 was unstable on
  every load; the vel_bw a config said wasn't the loop's real bandwidth.
- Cause:   the observer's torque model only acts above `lp` (50 Hz). A
  steady acceleration a is tracked with an error a/w^2, and the reported
  velocity (acc_sum, without the proportional correction 2 d w e) lags the
  true one by 2 d a / w (1.8 ms x a at w 1000, d 0.9). In the speed loop
  that is positive acceleration feedback: the effective inertia is
  j (1 - 2 d vel_bw / w), so the real bandwidth is vel_bw / (1 - 2 d vel_bw / w)
  (650 for a configured 300), unstable at vel_bw = w / 2d = 556. It also
  stands in for missing acceleration feedforward, which is why feedforward
  alone looked harmful.
- Fix:     `vel1.bc = 1` adds the correction to the reported velocity
  (`vel1.bc_lp` [Hz] filters it against quantization). Use it together with
  acceleration feedforward (`vel_int0.mode = 1`) and retune: vel_bw is then
  the real bandwidth. Portal: following error 115 -> 7 um at 0.7 g;
  linear axis at 2 m/s^2: 3.7 -> 0.5 mrad (`tests/acc_ff_linear.test`). With
  bc on by default the host suite's motors all still pass; only configs
  tuned with the lag in place (portal, two arm detector thresholds) move,
  so it stays opt-in.

## 2026-10-21  LinuxCNC's vel-cmd is half a servo period late; acc feedforward over sserial
- Area:    `shared/comps/vel_int.c`, `conf/template/sserial.txt`
- Status:  Fixed (opt-in `vel_int0.mode = 1`)
- Symptom: velocity feedforward lagged; no acceleration feedforward over
  smart-serial (vel0 is off in sserial.txt; on, it is a filtered derivative).
- Cause:   joint.N.vel-cmd is the average over the last period. LinuxCNC's
  planner moves with constant acceleration between updates.
- Fix:     mode 1: velocity and acceleration from the last three positions
  (exact for the planner: a = (d1 - d0)/T^2, v = d1/T + a T/2, T =
  1/cmd_freq), quadratic interpolation, acc_out -> rev0.out_dd ->
  pid0.acc_ext_cmd. Mode 0 passes vel0.acc through, as before.

## 2026-10-21  vel_int mode 1: a jump while standing kicks the next move (POS_ERROR)
- Area:    `shared/comps/vel_int.c` (mode 1)
- Status:  Fixed
- Symptom: on some portal origins (X 400 and 450, not 420 or 500) the
  first move faulted with POS_ERROR at once; the drive ran backwards.
- Cause:   standing still, LinuxCNC's packets repeat and aren't "new", so
  the history p2 kept whatever came before the stop. After a jump in the
  command while stopped (here portal_sim's unsynced first command, the raw
  scale, then the offset one), the next move's first packet computed
  a = (d1 - jump) / T^2, about 2.7e6 rad/s^2.
- Fix:     a stop (v = 0 or no change) sets p2 = p: the history is
  "standing at p". `host/tests/acc_ff_jump.test` (fails before).

## 2026-10-21  portal_sim sent an unsynced command before the scale offsets were set
- Area:    `host/portal/portalcore.c` (`ptcore_set_cmd`)
- Status:  Fixed
- Symptom: as above; with mode 0 harmless.
- Cause:   until the offsets were known (5 exchanges), the command was the
  raw machine position (400 mm), then about 0: a jump LinuxCNC never sends.
- Fix:     until synced, each drive gets its own feedback as command (as
  LinuxCNC follows the feedback while disabled).

## 2026-10-21  portal files: `cogging` lines never parsed; fault_code crashed without a Y2 drive
- Area:    `host/portal/portalcore.c`, `host/portal/portal_sim.c`
- Status:  Fixed
- Symptom: `cogging y1 28 22.86 30` -> "bad line"; `print fault_code` on a
  file with only `drive y2 none` segfaulted.
- Cause:   the number parser started at the motor's name (n = 0 numbers);
  fault_code called the unloaded drive's `pin()` (NULL).
- Fix:     parse the numbers after the name; skip drives that never
  loaded. `host/portal/tests/portal_retrofit*.test`.

## 2026-10-21  Gantry: Y1 and Y2 fight at 160-235 Hz in the bridge's yaw
- Area:    gantry drive tuning (`conf0.vel_bw`, `conf0.cur_bw`), `host/portal/machine/retrofit`
- Status:  Fixed in simulation with the gantry link (`shared/comps/gantry.c`);
  Workaround on hardware until the drive-to-drive link exists (cur_bw 2000
  or a lower vel_bw)
- Symptom: Y1 and Y2 currents opposite, +-4 to +-7 A at 160-235 Hz, while
  moving (laser3015, cmm) or after reversing at slow speed (pcbdrill); with
  one Y motor, against the bridge's twist (dispenser). Masses, modes, the
  portal's own machine fine.
- Cause:   each Y drive is tuned for its share of the moving mass; in the
  yaw (Y1 against Y2) it moves only 2 J / L^2 of the bridge (18 of 73 kg on
  the laser, 4.7 of 21.5 kg on the driller): the velocity loop is 4-5x as
  fast there and meets the default current loop (1000 rad/s). Guide
  friction damps it on some machines (it appeared without friction on the
  laser: 11.5 A).
- Fix:     `conf0.cur_bw = 2000`, or `conf0.vel_bw` 200-300. dynwiz's
  `mass` and `cogging` steps detect it (a sustained line in the current)
  and `write` proposes vel_bw x 0.6. The real fix: the gantry link (next
  entries): the two Y drives exchange position error and velocity, and
  each feeds its pid the yaw at r_vel ~ m_yaw / m_side of the velocity
  gain. The fight is gone at the default gains on laser3015, cmm and
  pcbdrill (cmm: 10 A at 208 Hz -> 0.01 A, rack 118 -> 2.4 urad), and
  vel_bw can double. `host/portal/tests/portal_gantry*.test`.

## 2026-10-21  Brake chopper above the drives' max_dc_volt never helps
- Area:    `host/portal` `bus` lines, real supplies
- Status:  Note
- Symptom: HV_VOLT_ERROR at 2 g with a chopper set to switch on at 390 V.
- Cause:   `conf0.max_dc_volt` is 380 (conf/template/conf.txt): the
  drives trip before the chopper conducts.
- Fix:     chopper on below it (360 V in the retrofit files); on a real
  machine, check the resistor module's threshold against max_dc_volt.

## 2026-10-21  Moving mass from the current: a ringing head biases a per-sample fit
- Area:    `linuxcnc/dynwiz/dynident.py` (`mass_fit`)
- Status:  Fixed
- Symptom: X masses 14 % high (cmm) or 18 % low (pcbdrill); dynwiz would
  have proposed a wrong conf0.j.
- Cause:   the head swinging on its springs adds a force that, over the
  short accelerations (36 ms at 2 g), sits at whatever phase it has.
- Fix:     fit the impulse: both sides summed over each move's samples;
  the head's part then is its momentum, which stays small. All five
  simulated machines within 3 %.

## 2026-10-21  Step-response modes: the base and the servo look like the head
- Area:    `linuxcnc/dynwiz` (`modes`)
- Status:  Workaround
- Symptom: the strongest ring after a step was 17 Hz at the bridge's ends
  (pcbdrill: its frame on its feet) or 15 Hz everywhere (dispenser: the
  position loop's own settling, pos_bw 100 rad/s), not the head.
- Cause:   the scales are on the frame and only see the head through its
  reaction on the servo-held carriage; a light, stiff head (1.2 kg at
  85-140 Hz on 1.8 kg) barely shows at all.
- Fix:     the three strongest peaks per position; a frequency within 3 %
  at every position is the base's and is left out; the current is used
  where it is clearer than the scale; a fit that doesn't bend like a bridge
  is marked doubtful and not written; `--use-tool` for a sensor on the head.

## 2026-10-21  HAL sampler: a second instance needs its own depth
- Area:    LinuxCNC `sampler` (2.9)
- Status:  Note
- Symptom: `loadrt sampler depth=20000 cfg=...,...` then `addf sampler.1`:
  "function 'sampler.1' not found".
- Cause:   depth is per instance; an instance without one isn't created.
- Fix:     `depth=20000,20000`.

## 2026-10-21  Gantry link: the partner's data must arrive within ~1 ms
- Area:    `shared/comps/gantry.c`, `host/portal` (`glink DELAY EVERY`)
- Status:  Known
- Symptom: with the link's latency at 2 ms the fight came back at the
  bridge's middle; at 3 ms (a relay through LinuxCNC and smart-serial at
  1 kHz) it is as bad as without, SAT_ERROR at 4 ms.
- Cause:   the partner's velocity feeds the fast loop, where the fight is
  (200 Hz: 2 ms is 144 degrees).
- Fix:     a drive-to-drive link, not LinuxCNC: classic CAN between the two
  Y drives (stmbl v4 P10: CAN1 without a transceiver, can-support branch),
  an 8-byte frame each way every 400 us (68 % of 1 Mbit/s), ~600 us
  latency: simulated as `glink 3 2`, stable. Stability with the link: the
  yaw's velocity bandwidth vel_bw r_vel / (m_yaw / m_side) up to about
  1.8 cur_bw.

## 2026-10-21  Gantry: what didn't help (inertia split, load-split lead)
- Area:    `pid0.j_mot / j_sys / j_lpf`, pcomp
- Status:  Note
- Symptom/Cause: (1) the pid's frequency split of the inertia (j_mot = the
  yaw's mass, j_sys the rest, above j_lpf only j_mot) can't tell the yaw
  from the common mode, and its low-pass sits at the speed loop's crossover:
  worse, POS_ERROR. (2) A per-side lead in pcomp for the carriage's load
  split (Y1/Y2 apart by G (X - x0)/L a): rack grew with either sign. The
  stiff Y drives already hold the quasi-static split (16 urad at 1 g with
  the carriage off-centre); the rack left is dynamic.
- Fix:     none needed; the gantry link instead. Removed from pcomp.

## 2026-10-26  Portal: the linear motors run out of bus voltage at 1.3 m/s
- Area:    host/portal (claude/portal-dynamics), host `hw/hv.c` (the F3's voltage limit)
- Status:  Open (simulation; no portal hardware)
- Symptom: Merging claude/portal-dynamics into master: portal_move's tool
  path error 177 um (limit 100, the branch 60), the frame moving 562 um (114);
  portal_racking's Y1 current 1.06 x (limit 1.05); portal_momentum's second
  move ends elsewhere. Marked @todo.
- Cause:   Master's simulated F3 limits the output voltage vector to what the
  bus can make (vbus / sqrt 3); the branch's limited ud and uq one by one, up
  to 1.34 x that. The Baldor LMCF08F at 1.3 m/s needs ~130 V back-EMF plus
  R i (10.5 ohm) against 188 V from a 325 V bus: the moves are voltage
  limited. Without the vector limit the merge reproduces the branch's numbers
  (60 um, 114 um). portal_momentum faults (POS_ERROR) on its second move on
  both; it only checks momentum and frame travel, and master brakes after the
  fault where the branch coasted.
- Fix:     Not yet: slower or lower-acceleration moves, a higher bus (a PFC
  front end, 400 V), or motors with a lower Kf. Then drop the @todo lines.
- Also:    linuxcnc/dynwiz `make test-sim` (not in host check): 4 of 8 fail
  on the branch itself on the bench Pi (dispenser: "the scales can't see the
  head"; pcbdrill, write_confs: "math domain error"; write); after the merge
  test_portal fails instead of test_write ("math domain error", likely the
  same voltage limit). `make test` (dynident) 6/6.

## 2026-10-26  sserial pos_advance is 0.2 ms long since idx_home runs before linrev
- Area:    `conf/template/sserial.txt` (sserial0.pos_advance 0.0008), idx_home rt_prio
- Status:  Open (needs the bench)
- Symptom: The portal simulation's following error (LinuxCNC's command
  minus the drive's reported position) grew from ~8 to ~228 um at 0.7 g on
  master; the motion itself was the same.
- Cause:   sserial0.pos_fb is extrapolated by pos_advance (0.8 ms) for the
  link's latency. Since idx_home0.rt_prio went to 2.05 (2026-10-17, index
  homing) linrev reports the position one rt cycle (0.2 ms) fresher, so the
  same advance now leads by 0.2 ms: at 1 m/s that reads as 0.2 mm.
- Fix:     0.0006 restores the portal's numbers in simulation. Not changed:
  it alters every drive's reported position; check it on the bench first
  (hwtest soak's ferror_max at 500 mm/s should drop by ~0.1 mm).
- Also:    2026-10-27, the simulated CN 720 (host/mill, ball screws, SEW
  CMP40M) merged with master: mill_move's following error 16.9 / 17.2 um
  against 15 (the branch: under 15); with pos_advance 0.0006 10/10. Marked
  @todo there too.
- Also:    2026-11-11, tools/sserial_advance.py (from stmbl_freak) fits it from LinuxCNC's following error. On the
  simulated drive (hwtest/burnin-sim `make test-advance`) it gives 0.00059 with 0.0006 configured (-9 us, inside
  the scatter) and finds a 0.5 ms error put in over the console. Run it on the bench drive to close this.

## 2026-10-23  brdstepper KiCad project: what KiCad 7 headless can't do, and the board's room
- Area:    hardware/brdstepper/gen (gen.py, check.py, pcb.py, drc.py)
- Status:  Workaround
- Symptom: `kicad-cli sch erc` / `pcb drc` don't exist (KiCad 7.0.11, the
  apt version here; the KiCad 8 PPA is blocked). `ZONE_FILLER.Fill`
  segfaults in a headless pcbnew; `FOOTPRINT.Flip` segfaults on a footprint
  not yet on a board; `SaveBoard` rewrites the .kicad_pro and drops its net
  classes and sheet list.
- Cause:   ERC/DRC came to kicad-cli in KiCad 8; the others are pcbnew 7's
  Python bindings.
- Fix:     check.py checks KiCad's own netlist against parts.py plus ERC's
  pin-type rules; drc.py runs DRC through pcbnew.WriteDRCReport; the GND
  plane is left unfilled; footprints are added to the board before they are
  flipped; pcb.py writes its net classes back after saving.
- Note:    the *_ThermalVias QFN footprints have a copper pad on the far
  side as well: a QFN on the bottom puts copper on the top. And 28 x 28 mm
  with both variants' connectors (USB-C, 3 GH, XH 3) and the M2.5 holes'
  6 mm courtyards is full: J3 is pads and J7 the 1.27 mm 5-pin (both
  options the document allows), U4 turned 90° so J2's pins pass beside it.

## 2026-10-25  vibration sensor: a strong tone's skirt read as chatter
- Area:    shared/vibdsp.c (vib_peak), shared/comps/vib.c (chat_f, chat_a)
- Status:  Fixed
- Symptom: (simulator) milling without chatter still reported chat_a
  0.29 g at 436 Hz: next to the 400 Hz tooth passing.
- Cause:   the search skipped bins within 3 of a spindle harmonic, but then
  summed +-3 bins around the bin it found, which reached back into the
  excluded tone's Hann main lobe.
- Fix:     exclude +-4 bins, and leave excluded bins out of the sum. Chatter
  within 4 bins of a spindle harmonic (52 Hz at fft_n 2048, 26 Hz at
  4096) is not separated from it.

## 2026-10-25  The console prints every pin a name starts with
- Area:    the console (hal_parse), host tests (@expect PIN[k])
- Status:  Note
- Symptom: `vib0.crash` printed crash_g, crash_reset, crash and crash_peak,
  so a test's crash_peak[1] was the value printed with the crash query.
- Cause:   pin queries match by prefix.
- Fix:     name pins so that an alarm's name is no prefix of others
  (vib0.crash, shock, shock_lim, reset).

## 2026-10-25  vibsensor: 4096-point FFTs and the HAL's pools didn't fit 128 KB
- Area:    vibsensor/ (Makefile HAL_SIZES), shared/comps/vib.c, shared/vibbuf.h, shared/comps/vnode.c
- Status:  Fixed
- Symptom: the first link overflowed RAM by 58 KB.
- Cause:   the FFT input double buffer (32 KB) plus a copy for the FFT
  (16 KB) and im (16 KB), a 4096-sample vibbuf (24 KB), a spectrum copy
  and frame array for vnspec (13 KB), and the HAL's default pools
  (1024 pins, 16 KB of contexts: 26 KB).
- Fix:     the FFT works in the collected block; vibbuf 1024 samples
  (38 ms; rt drains it every 0.2 ms); vnspec builds frames one at a time;
  the sensor's HAL pools -DHAL_MAX_PINS=320 -DHAL_MAX_COMPS=8
  -DHAL_MAX_CTX=4096; config text 6 KB, Tx ring 64. Now 108 KB.
- Note:    a component name must not contain a digit (the console reads
  `tmp1170.temp` as comp tmp, instance 1170): the TMP117's component is
  `thermo`.

## 2026-10-26  Vibration levels flipped at a threshold, and tripped on the filters' start
- Area:    shared/comps/vib.c (level, temp_level), host/tests/vib/levels.test
- Status:  Fixed
- Symptom: (vibmon --sim) a sensor at 4.4 mm/s, next to vel_warn 4.5, sent
  a level event most reports, each a line in millweb's event log. With
  hysteresis added, a steady 11.04 mm/s then stayed at alarm (11.2): the
  first report after start had passed it.
- Cause:   no hysteresis; and the high pass and velocity filters ring for a
  few hundred ms after start (gravity's 1 g step on z).
- Fix:     a level falls back only 10 % below its threshold (temperature
  2 degC); levels are judged from 0.5 s after the filters were (re)made.

## 2026-10-26  rlpsij: a light rotor with a slow l/r gets j and friction wrong
- Area:    shared/comps/rlpsij.c (state 4), host/tests/motor_sew_cmp40m.test
- Status:  Open


## 2026-10-26  rlpsij: a light rotor with a slow l/r gets j and friction wrong
- Area:    shared/comps/rlpsij.c (state 4), host/tests/motor_sew_cmp40m.test
- Status:  Fixed
- Symptom: the SEW CMP40M (r 9.96 ohm, l 22.75 mH, j 1.8e-5 kg m^2,
  psi 0.1455, 3 pole pairs) identifies r, l, psi and the pole count right,
  but j 24 % high and friction at half. With 3x the inertia every value is
  within tolerance.
- Cause:   (likely) at test_cur the rotor reaches max_vel in under 1 ms,
  less than the electrical time constant l / r = 2.3 ms: the drive
  segments are mostly current rise, and the momentum fit trades j against
  friction.
- Fix:     not yet; the test carries @todo. Closed-loop soak of the motor
  passes (gen_soak_tests.py --only sew_cmp40m). On the machine the gear
  unit and the load add inertia.

## 2026-10-26  kigen: GND in a wide-clearance net class fails fine-pitch parts
- Area:    hardware/kigen (sch.py net classes), hardware/vibsensor/gen/parts.py
- Status:  Note
- Symptom: DRC on the vibration sensor's board: four clearance errors
  between the IIS3DWB's own pads (0.5 mm pitch, 0.15 mm apart).
- Cause:   GND was in the "Power" net class (0.2 mm clearance), and LGA /
  QFN pads of the same part sit closer than that.
- Fix:     a board's NETCLASS_POWER (gen/parts.py) leaves GND out where
  fine-pitch parts have ground pads (vibsensor); brdstepper keeps its
  classes (no violation there).


## 2026-10-26  kigen: connector rows at 45 degrees collide in a chamfered tail
- Area:    hardware/vibsensor/gen/board.py (two M8 sockets IN / OUT)
- Status:  Note
- Symptom: J1 / J3 rotated 45 degrees to face the tail's chamfers gave 26
  courtyard violations; placed near the corner, "overlaps where fixed".
- Cause:   kigen's courtyards are axis-aligned boxes, so a 45-degree row
  grows its box into the M2 hole and the other row; its corner crossed
  the tail chamfer.
- Fix:     the lead pads as rows along the long edges at (-9.4, +-7.35),
  rotation 90; the socket's leads bend to them inside the potting.

## 2026-10-27  SEW CMP40M resolver cable: pairs found by resistance
- Area:    conf/sew_cmp40m.txt (RH1M resolver on res_fb0)
- Status:  Note
- Symptom: SEW's green resolver cable cut off its D-sub; which pair is
  excitation, sin and cos.
- Cause:   colours only; SEW's tables disagree on pins.
- Fix:     pairs by D-sub pins (3/8, 1/6, 2/7) and resistance: the odd one
  out is the excitation (grey/pink 77.4 ohm), sin and cos match
  (green/yellow 67.5, blue/red 67.3). Wiring to the RJ45 in the config's
  comments. The KTY84 is on brown/white (576 ohm at ~20 C), not
  violet/black: that pair reads 1 ohm, a bridge at the motor end.

## 2026-10-27  servoterm-cli ignored SIGTERM in interactive mode
- Area:    servoterm-cli/servoterm-cli.c (the interactive select loop)
- Status:  Fixed
- Symptom: `kill` on an interactive servoterm-cli did nothing; a test
  driving it through a pty hung until its timeout.
- Cause:   the loop retried select() on EINTR without looking at stop_req,
  which the signal handler sets.
- Fix:     the loop runs while !stop_req. Found by
  host/tests/test_servoterm_ident.py (drive name in the prompt).

## 2026-10-27  millweb: a moving-table machine in the 3D view
- Area:    webui/mill/js/app.js (buildBuiltin, workG), machmodel.js
- Status:  Note
- Symptom: the 3D view drew everything in the work's frame with a gantry
  moving over it; a fixed-bridge machine (CN 720) would show its base and
  bridge sliding in Y.
- Cause:   one frame for both layouts.
- Fix:     machine.json `type` (gantry | bridge). For a bridge the view keeps
  the base and bridge still (the tool at y 0) and moves workG (fixtures,
  toolpath, trail, travel box) and the built-in table with -Y. Anything that
  turns a view position back into machine Y must add workG.position.y (the
  follow camera does).

## 2026-10-27  mill_sim: a 2 kHz servo thread looked jittery, the harness wasn't
- Area:    host/mill/mill_sim.c (servo_period, tool_mm)
- Status:  Fixed
- Symptom: at 2 kHz the tool seemed to ripple 5.3 um rms against the command
  at 6.3 m/min (1 kHz: 0.3 um), exactly v x 100 us / 2.
- Cause:   the harness measured the tool after 2 or 3 rt cycles (0.5 ms is 2.5
  of them) but compared it with the command at the nominal time; it also
  handed the drive each packet at the rt cycle before its send time.
- Fix:     packets arrive `latency` (50 us) after their send time, taken at
  the next rt cycle; the tool is moved back along its velocity to LinuxCNC's
  time. The real ripple: 0.27 um at 1 and 2 kHz. A vel_int option that puts
  the packets on the servo grid changed nothing and was dropped.

## 2026-10-27  mill_sim: a second feedback read a cycle late
- Area:    host/mill/mill_sim.c (tick: enc_fb1.sim_pos)
- Status:  Fixed
- Symptom: with a linear scale blended into the loop, a Y rapid at 27 m/min
  ended 85 um off; the scale lagged the motor by 0.056 rad at speed.
- Cause:   hv0 moves the simulated rotor over the rt cycle before enc_fb0
  reads it (the drive sees the end of the cycle); the harness gave enc_fb1
  the load's position at the start: 200 us apart.
- Fix:     the scale is read at the end of the cycle too (s + v RT). Any
  simulated second feedback needs the same.

## 2026-10-27  Ball-screw axes: the screw sets the velocity bandwidth
- Area:    host/mill (CN 720 model), pid0.vel_bw
- Status:  Note
- Symptom: vel_bw 800 rad/s rings, 1200 trips (Y: the 40 kg table on about
  45 N/um, motor side ~20 kg equivalent).
- Cause:   the screw-load mode between motor and table.
- Fix:     vel_bw 500, pos_bw 60 (host/mill/machine/x.conf ...). Retune with
  the real masses; tap-test the screws' modes.

## 2026-10-27  A 10 um scale in the position loop hunts; blend it instead
- Area:    shared/comps/fb_switch.c (joint_tc), host/mill
- Status:  Note
- Symptom: position loop on a 10 um scale: contours 2-3 x worse than on the
  resolver, the tool 3-4 um off at rest (it hunts within a count).
- Cause:   the scale's quantization in a loop of pos_bw 60 and the screw's
  wind-up between the motor and the scale.
- Fix:     fb_switch0.joint_tc > 0: the loop on the motor's feedback, pulled
  to the scale over joint_tc. 0.2 s: a warm screw's 38 um error -> 4 um,
  circles 3.7 um rms; 3 s: circles as the resolver's, slow on lead error.
  Lead error belongs in LinuxCNC's screw compensation, measured once with
  the scale; the blend then only follows temperature.

## 2026-10-27  halsampler's first line can be "overrun"
- Area:    hwtest/mill-sim/mill_test.py (any halsampler recording)
- Status:  Workaround
- Symptom: numpy.loadtxt failed on every program's recording but the first;
  the runs looked like they had no samples.
- Cause:   halsampler prints "overrun" when the sampler's FIFO filled before
  it read (samples from before the enable); it is a line of text first.
- Fix:     read only the rows with all the columns, and count gaps in the
  sample numbers while cutting (mill_test.py fails a run with gaps).

## 2026-10-27  stmbl_mill: the drives' cmd_freq follows the servo thread
- Area:    host/mill/millcore.c (mccore_servo), real drives' configs
- Status:  Note
- Symptom: a 2 kHz servo thread with vel_int0.cmd_freq left at 1000 makes
  the drive's command interpolation (vel_int mode 1) take the packets for
  twice as far apart: its velocity comes out half, its acceleration a
  quarter.
- Cause:   cmd_freq is a setting, not measured.
- Fix:     the simulation sets it from the period; on a real drive put
  vel_int0.cmd_freq = 2000 in the config for a 2 kHz thread.

- Cause:   not the l/r (that guess was wrong: the drive current adapts down
  to 0.32 A and segments last ~40 ms). Each segment lasted between SEG_MIN
  and 4 * SEG_MIN, so drive_cur never changed and state 4 settled into a
  limit cycle of identical segments: the momentum fit had only two distinct
  equations (drive, coast, mirrored) for four unknowns, and |v| always
  within max_vel / 2..max_vel made friction and damping 0.994 correlated.
  It traded friction into damping; state 5 then used that friction as
  feedforward, the rotor stuck at test_vel / 10, and read friction low too.
- Fix:     every other pair of drive segments stops at max_vel / 2 (only
  full-speed segments adapt drive_cur). j +5 %, friction +2 % (was +24 %,
  -55 %); the other motors' friction errors shrink (rx60_456 -9 -> +1 %,
  p50b -8 -> -0.5 %). Test: motor_sew_cmp40m.test (no longer @todo).

## 2026-10-26  rlpsij state 5: a start-up kick winds the speed integrator
- Area:    shared/comps/rlpsij.c (state 5)
- Status:  Fixed
- Symptom: with the state 4 fix above alone, p50b, weiler_x and
  syn_servo_2kw read friction 25-60 % low; which motors fail depends on
  the direction state 4's brake ends in.
- Cause:   in the simulated drive the current loop barely follows the brake
  (iq ~0 for a -1.5 A command) and overshoots when state 5 starts (0.9 A for
  a 0.1 A command): the rotor kicks to ~20 rad/s, and the speed integrator
  (gain jq * vel_bw^2 / 4, slow) winds ~-0.13 A while it slows down. At
  test_vel / 10 the rotor then stands still with negative current, and the
  phase reads a wrong friction current.
- Fix:     state 5 integrates the speed error only within test_vel / 2 of
  the command or below test_vel / 2 (breakaway). Tests:
  motor_p50b.test, motor_weiler_x.test, motor_syn_servo_2kw.test fail
  without it (with the state 4 fix in).

## 2026-10-26  make check: test_step2cell.py needs libGLU (gmsh)
- Area:    host/tests/robot/test_step2cell.py, cloud containers
- Status:  Note
- Symptom: `make -C host check` stops at test_step2cell.py with
  "OSError: libGLU.so.1: cannot open shared object file"; the .test suite
  after it never runs.
- Cause:   the gmsh Python package loads libGLU, which the container lacks.
- Fix:     install libglu1-mesa, or run the remaining check steps by hand
  (`make -s -C arm all; make -s -C portal all; python3 tests/run_tests.py
  tests/*.test tests/ebrake/*.test tests/bus/*.test arm/tests/*.test
  portal/tests/*.test`).

## 2026-10-18  idpmsm: pole pairs wrong on heavy rotors
- Area:    `shared/comps/idpmsm.c` (state 2.2)
- Status:  Fixed
- Symptom: setup wizard over 35 simulated motors: 5 got 9-12 pole pairs
  (syn_spindle, syn_servo_2kw, manutec_r15_1, p50b, weiler_x).
- Cause:   the rotating field started at full test_vel; a rotor heavy for
  the test current can't pull in and swings; pp was a filtered ratio of
  instantaneous speeds, biased by the swinging.
- Fix:     the field ramps up over 1 s; pp = the field's travel / the
  rotor's over the last 2 s. All 35 right.

## 2026-10-18  idpmsm: the flux step spun light motors to the voltage limit
- Area:    `shared/comps/idpmsm.c` (state 3.2), `conf/template/id_pmsm.txt`
- Status:  Fixed
- Symptom: manutec_r15_1 (j 3.5e-4, 0.8 A) ran up to 700 rad/s (6700 rpm)
  during the psi measurement; with a wrong conf0.polecount it kept being
  driven with no current command.
- Cause:   (1) the speed loop was a slow integrator (error limited to
  test_vel / 100): huge overshoot. (2) id_pmsm left hv0.vel on the normal
  commutation chain, scaled by conf0.polecount (still a guess there): the
  F3 advanced the angle by it between packets and spun the field itself.
- Fix:     bang-bang: test_cur below test_vel, no current until 0.7
  test_vel; psi = the integral of uq - r iq over the rotor's travel while
  coasting (vel1 reads ~1 % high while slowing: 2 % in psi). The template
  sets hv0.vel = 0. drive_id_pmsm.test: psi -1.3 % (2 % tolerance).

## 2026-10-18  idm: micro motors saturate; inertia high with heavy friction
- Area:    `shared/comps/idm.c`, the setup wizard's mechanical step
- Status:  Workaround (inertia), Fixed (micro motors)
- Symptom: syn_micro (j 4e-7) faulted SAT_ERROR in id_mot. Light motors with
  friction large against the inertia's torque read j 1.3-7x high.
- Cause:   idm's adaptive inertia (which sets the loop gains) had a floor
  of 5e-6: gains 12x too high. At idm's 25 rad/s the friction's sign
  changes often and the least-squares fit puts the misfit into j.
- Fix:     floor 1e-7 and the wizard starts the inertia low; the wizard runs
  idm twice, the second time at 30 % of peak torque for the first (high)
  estimate and faster: within 25 % except fanuc_b05_6000 (2.3x) and
  sgmph_01a1 (2.4x), kept as TODO in host/tests/run_wizard_sim.py.

## 2026-10-18  The console prints pins with 6 decimals
- Area:    `shared/hal.c` (hal_print_pin: %f)
- Status:  Workaround
- Symptom: a micro motor's inertia (4e-7) read as 0.000000; 4.4e-5 as
  0.000044 (2 significant digits).
- Cause:   %f.
- Fix:     new console command `getf <pin>` (%.9g), used by the setup
  wizard. The normal print is unchanged (servoterm and scripts read it).

## 2026-10-18  idpmsm: inductance high when L/R is a few rt cycles
- Area:    `shared/comps/idpmsm.c` (L step)
- Status:  Known
- Symptom: r2aa04003f (L/R 55 us) L 2.7x high, sr60_4 (40 us) +15 %.
- Cause:   the square-wave L step resolves the current slope over a few
  5 kHz samples; with L/R near the period the slope isn't linear.
- Fix:     none yet; the wizard warns when L/R < 50 us.

## 2026-10-18  setup wizard: notes
- Area:    `servoterm-cli/setup/`, docs/setup_wizard.md
- Status:  Note
- Symptom: -
- Cause:   -
- Fix:     Gotchas found building it: idpmsm resets r/l/psi/pp to defaults
  when disabled (state 0): read results before disabling. A pin query
  prints every pin with that prefix (conf0.r also prints conf0.rt_prio):
  match the whole name. The scope stream (term0.send_step) fills the
  buffers while the wizard waits for the user: it sets send_step = 0. The
  host simulator's sim_board links the simulated motor to conf0, so
  identification tests need a --sim file with fixed values.

## 2026-10-18  A vertical axis drops while the holding brake closes
- Area:    `shared/comps/fault.c` (mot_brake, en_out)
- Status:  Fixed
- Symptom: burn-in axis, a 50 ms brake, 0.5 Nm hanging load: disabled at
  standstill it fell 18.7 rad (3 turns) before the brake gripped.
- Cause:   the outputs went off in the same cycle as the brake command;
  brakes take tens of ms to grip.
- Fix:     fault0.brake_time: the brake grips while the quick stop (or the
  dynamic brake) still holds the axis, then the outputs go off. Default 0
  (old behaviour); the setup wizard sets it and raises it until there is no
  sag. tests/ebrake/estop_brake_time.test.

## 2026-10-18  fb_switch0.pos_fb stands still while the drive is disabled
- Area:    `shared/comps/fb_switch.c` (fault0.en_fb)
- Status:  Known
- Symptom: the wizard's brake step saw no movement with the drive off
  although the axis fell 3 rad.
- Cause:   fb_switch only updates with en_fb.
- Fix:     read the feedback's own pin (enc_fb0.pos, res0.pos, ...) to watch
  a disabled axis.

## 2026-10-18  "The motor moves when enabled" doesn't prove the brake releases
- Area:    setup wizard, brake step
- Status:  Note
- Symptom: a brake on the wrong output (never released) passed a 0.3 rad
  move test.
- Cause:   the motor's peak torque (3x rated) is above a typical brake's
  (1.5x rated): it drags the closed brake.
- Fix:     the release test is by hand with the drive off and
  fault0.brake_release = 1: the shaft must turn freely.

## 2026-10-27  Motor temperature sensor: the HV board's reading went nowhere
- Area:    shared/comps/mtemp.c, conf/template/{pid,mpid,uf}.txt, setup wizard
- Status:  Fixed
- Symptom: a motor's KTY / PTC on the HV board's temperature connector
  protected nothing: fault0.mot_temp was linked to iit0.temp, the thermal
  model; hv0.mot_temp (the sensor's resistance in ohms) was only shown.
- Cause:   no conversion from ohms to degC, and no sensor type setting.
- Fix:     mtemp0 converts for conf0.mot_temp_type (0 none, 1 KTY84-130,
  2 PT1000, 3 PTC, 4 NTC, 5 NC switch); fault0.mot_temp = max(sensor,
  model); open / shorted wire, tripped PTC / switch stop the drive.
  Default 0 keeps the old behaviour. The wizard asks the type and checks
  the cold reading (setup api 2).

## 2026-10-27  The motor temperature input is on the HV side
- Area:    HV board, motor temperature connector; SEW CMP feedback cables
- Status:  Known
- Symptom: none yet; a wiring hazard. SEW (and others) run the KTY pair in
  the feedback cable next to the resolver.
- Cause:   the F3 reads the sensor (stm32f303/src/comps/io.c), on the HV
  side at the DC bus' potential; the resolver / encoder is on the LV side.
  Moved to the HV board, the KTY pair sits at bus potential beside LV
  pairs, separated only by the wires' insulation.
- Fix:     keep the KTY pair's ends insulated and away from the feedback
  RJ45 (the wizard's wiring text says so). Not checked on hardware: a
  bench reading of the input (ohms vs a resistor) is still to do.

## 2026-10-27  Wizard: a bad temperature sensor faulted the drive before the check
- Area:    servoterm-cli/setup/su_steps.c (step_base)
- Status:  Fixed
- Symptom: with an open sensor wire or the wrong type, the base step said
  only "The drive reports fault 7 with the first config."
- Cause:   a broken sensor reads as trip + 10 degC, so fault0 stops the
  drive (MOT_TEMP_ERROR) within 5 s; the fault check ran first.
- Fix:     the sensor check runs before the fault check and says which
  (open, short / another type, implausible reading).

## 2026-10-27  HAL_MAX_COMPS (32) full: a test's second extra comp didn't load
- Area:    shared/hal.h; host/tests/motor_*.test (generated)
- Status:  Fixed
- Symptom: after mtemp joined the pid template, 23 motor tests failed with
  "scale1.out0 was never printed": `load scale` twice, the second missing.
- Cause:   the drive config already used 30 of 32 comp instances; mtemp
  made 31, the tests' two scales 33. `hal` shows it: "HAL_MAX_COMPS 31/32".
- Fix:     HAL_MAX_COMPS 40 (~0.5 KB RAM on the F4). A user's config
  loading extra comps would have hit the same limit.

## 2026-10-27  call_cmd: a long command argument overflowed the stack
- Area:    `shared/commands.c` (call_cmd), every console (drive, F3, host, vibration sensor)
- Status:  Fixed
- Symptom: tests/vib/node.test failed on the bench Pi (32-bit ARM), also on
  claude/mill-webui alone: the sensor never took its node number; on x86 it
  passed.
- Cause:   call_cmd split a line with sscanf(" %[a-zA-Z_0-9] %[ -~]") into
  64-byte buffers, unbounded: the SET frame's 67-character argument ran past
  `a` on the stack. Where it landed decided whether anything broke.
- Fix:     bounded fields (%63, %127; `a` is 128 bytes). Test:
  tests/vib/node.test (fails on ARM without it).

## 2026-10-28  The console showed no motion while homing, then a jump
- Area:    webui/mill/server/machine.py (status: pos, mach)
- Status:  Fixed
- Symptom: Homing on the bench GUI: the positions stood still (0) while
  the axes homed, and jumped to the home positions at the end.
- Cause:   millweb showed LinuxCNC's axis positions (stat.actual_position),
  which LinuxCNC's motion updates only once every joint is homed; homing
  runs in joint mode, so they stood still until the last joint was done.
- Fix:     until every joint is homed each axis shows its joint's position
  (stat.joint_actual_position; a gantry's first joint). Each axis still
  steps once when it is homed: from where it started (0) to machine
  coordinates. Test: test_millweb.Protocol.test_positions_follow_the_joints_until_homed.

## 2026-10-28  Bench: the tool setter never tripped; the 3D view drew it elsewhere
- Area:    webui/mill/server/machineconf.py (simulated probe), bench/mill.hal, test/sim/mill.hal; machine.py (hello), js/app.js, js/live.js
- Status:  Fixed
- Symptom: Measure on the Tools page went down to Z -215 over the setter at
  X 250 Y 20 and stopped "without making contact"; the 3D view showed the
  setter at X 980.
- Cause:   (1) the simulated probe compared joint.N.motor-pos-cmd (the motor's
  count from where it started) with its trip height, not the machine
  position: Z's start sat 20 mm below the switch, so at the bottom of travel
  the motor read -195 and the tip never got below it; with random starts
  (sim_at random) anything. (2) The console only learnt *whether* there is
  a setter; the 3D models put it at fixed places (X 980 Y 20, or the bridge
  table's corner).
- Fix:     the probe takes joint.N.pos-fb (machine coordinates); hello's
  machine.toolsetter is {x, y, z_above, z_ref, travel} and both models and the
  demo place the setter there. On the bench: trips at Z -195.0 over X 250 Y
  20 (T1 50 mm). Tests: test_hello_and_static (the setter's position),
  backend_suite's hello check; the probe wiring by hand (no simulated-probe
  test with an offset start yet).
- Then:    2026-10-28, the simulated probe touches only the stock and the
  setter: the stock's box from the 3D setup's workpieces (millweb sets
  probe-sx/sy/sz at 2 Hz), the setter within 10 mm of its X Y at z_ref, and
  the tool tip from each tool's true length (SIM_TOOLS / the table's when
  first used), not the active offset (Measure cancels it). Bench: T1 62.408
  (true 62.415), T3 48.123 (48.13), over the stock Z -195.03, beside it no
  contact. Tests: backend_suite "the simulated probe touches the setup's
  stock and the tool setter, nothing else", "the tool setter measures"
  (T3 51.25, its table 48.13), test_sim_probe, test_sim_probe_stock_box_and_tool_lengths.

## 2026-10-28  millweb 3D: see-through objects flicker where two surfaces meet
- Area:    webui/mill/js/setup3d.js (applyLooks, stableOrder), machmodel.js
- Status:  Fixed
- Symptom: in see-through mode (fixtures / workpiece "glass") the view
  flickered where two surfaces lie at the same level (the stock on the
  vise, the vise's jaws on its base), changing as the view turned.
- Cause:   see-through materials don't write depth, so three.js sorts them
  by their objects' distance every frame; two at the same level swap places
  as the camera moves, and the blend changes with the order.
- Fix:     every see-through mesh gets its own fixed renderOrder (per object,
  per mesh inside it), and a polygon offset pushing it back (never forward,
  so the toolpath on the stock top stays in front). Machine model parts
  with opacity < 1 get a fixed order behind the setup's.

## 2026-10-28  millweb 3D: "orange sparks" at some view angles only
- Area:    webui/mill/js/app.js (scene setup: trail, chips)
- Status:  Fixed
- Symptom: the tool threw orange sparks at some view angles, none at others.
- Cause:   the chip particles (and the tool trail) are buffers rewritten
  every frame, but their bounding spheres were computed once (the chips' at
  Z -5000, all parked there). three.js culled them by that stale sphere: they
  showed only when it happened to be in view.
- Fix:     frustumCulled = false on both; the chips are aluminium-grey now.
  Any geometry whose positions change per frame needs this (or
  computeBoundingSphere after each change).

## 2026-10-28  LinuxCNC 2.9: an NGC-only M6 remap for a rack changer
- Area:    webui/mill/server/machineconf.py (toolchange_ngc, atc)
- Status:  Note
- Symptom: -
- Cause:   -
- Fix:     `REMAP=M6 modalgroup=6 ngc=toolchange` without a Python prolog
  works: the sub reads #<_current_tool> / #<_selected_tool>, ends with
  `M61 Q#<_selected_tool>`, and M70 / M72 keep the modal state (G43 stays as
  it was). M66 L3 sets #5399 to -1 on a timeout (abort then). M0 inside the
  remap pauses for a manual change (resume continues). motion's digital I/O
  needs `num_dio` on motmod. Checked in LinuxCNC 2.9 (sim joints, 4 pockets,
  slide-in): T2, T3 swapped through the rack, T7 by hand.

## 2026-10-28  backend_suite: "X moves through the drive" fails now and then
- Area:    webui/mill/test/backend_suite.py (supervisor: an stmbl drive on X)
- Status:  Open
- Symptom: once in a full `make test-backend` run: joint.0.motor-pos-fb
  599.990417 vs stmbl-sim.0.pos_fb 599.990173; the case alone passes.
- Cause:   it reads both pins in one hal_values call and wants them equal,
  but the drive may still be settling and the two are read a servo cycle
  apart.
- Fix:     idea: wait for inpos, or compare within 1 µm.

## 2026-10-29  A new drive's erased config flash: servoterm-cli --load aborted
- Area:    src/config.c (showconf, flashloadconf, conf_flash_text), host/drive.c, shared/confident.h (conf_text)
- Status:  Fixed
- Symptom: The first config load into a new drive (blank F4, flashed over
  DFU): "no ack for line 1 (appendconf #stmbl_conf_version 1), got:
  stmbl_conf_version 1", load aborted.
- Cause:   The config sector had never been written: erased flash, all 0xFF
  with no terminating 0. showconf printed it as a string (on past the
  sector until some 0 byte), flashloadconf copied 15 KB of it into the
  unterminated RAM config. servoterm-cli's backup read it with showconf, took
  a 0xFF for a scope frame's marker and swallowed the next 8 bytes: the
  first ack's "adding #".
- Fix:     conf_text(): erased flash (first byte 0xFF) is an empty config, for
  the firmware and the simulator; showconf prints at most the config's size,
  flashloadconf terminates. Test: host/tests/test_servoterm_ident.py
  test_load_into_erased_flash (fails without it, as on the drive).

## 2026-10-29  After make btburn the drive came back in DFU at every start
- Area:    bootloader/src/main.c (the DFU request word in CCM), src (the app's `bootloader` command, SystemInit)
- Status:  Open
- Symptom: The new drive (USB 207D35A45631): make btburn (bootloader.py's
  `bootloader`, then DFU, download, leave to 0x08010000): back in ROM DFU
  0.45 s later; a leave to 0x08000000: DFU again at once; the next leave to
  0x08000000 booted the application. Flash read back exactly the build.
- Cause:   Not found. Fits the request word (0xD0F0B007 at 0x1000FE00)
  surviving into the application, whose SystemInit takes a request an
  older bootloader passed on, until a start through the bootloader cleared
  it.
- Fix:     Recovery: dfu-util -a 0 -s 0x08000000:4:leave -U <file> (a 4-byte
  read, then leave) until it starts. Next: reproduce on a drive with the
  debugger, check whether the bootloader's clear reaches CCM before the ROM
  jump.
- Also:    2026-11-11, another cause that fits (stmbl_freak's fix): the bootloader read PA13 (SWDIO, pull-up) once,
  right after turning the pull-up on; a pin still charging read low = "DFU requested". Now low on all 100
  samples (~2-20 ms) and never under a debugger (C_DEBUGEN), and RCC_DeInit before the ROM jump (AN2606: the ROM
  expects the reset clocks). Tests: host/tests/test_boot_logic.c, host/tests/check_boot.py. Needs the new
  bootloader on a drive (`make boot_btburn`) and a few btburn cycles to close.

## 2026-10-29  Bench: a new drive dropped off USB for good
- Area:    hardware (drive with USB serial 207D35A45631)
- Status:  Known
- Symptom: After its first flash it ran, answered `about`, then disconnected
  46 s after a start and never enumerated again (neither as STMBL nor DFU).
- Fix:     None: the user found the board faulty and replaced it.

## 2026-10-29  hv_update fails at CRC_CHECK with an old F3 bootloader (v0.9.18-184)
- Area:    f3_boot (on the HV board), src/comps/hv.c (hv_update)
- Status:  Workaround
- Symptom: A drive from v0.9.18-207 updated to master: hv_update went
  through ERASE_FLASH and SEND_APP, then FLASH_FAILED at CRC_CHECK, twice;
  afterwards the F3 stayed in its bootloader (fault 9, HV values frozen).
- Cause:   The image was written exactly (the F3's flash read back equals
  obj_hvf3/hvf3.bin, whose STM32 CRC is 0), but that board's F3 bootloader,
  v0.9.18-184, rejected it, at the update and at boot. Its source reads the
  same as today's; the binary on the board computes the CRC differently.
- Fix:     Replace the F3 bootloader: DC bus off, USB on the HV board's own
  micro-USB (P11; its GND is the HV side's, VBUS not connected), JP1 (bottom
  side beside P11, BOOT0 to 3.3 V) shorted while an isolated 24..48 V powers
  the HV input, then make f3_all_btburn. Afterwards the F3 ran master (hv=1).
  Drives with an F3 bootloader older than ~v0.9.18-207 may need this.
  Again 2026-11-05 on the desk drive 205735A45631 (HV board v207): erase
  acked after ~11 s, then SEND_APP got no write acks (0.4 s, FLASH_FAILED);
  a second try the same, a third stopped at SEND_TO_BOOTLOADER. The F3 sits
  in its bootloader (fault 9, hv0 values frozen, junk on the console from
  the packets' buf byte). Not the fanuc_tw interrupt: the same with
  `fanuc_tw0.enable = 0`. Recovery: the DFU route above.

## 2026-10-30  hardware/kigen: headless pcbnew 7 gotchas (route step)
- Area:    hardware/kigen (route.py, place.py)
- Status:  Workaround
- Symptom: `board.Remove(track)` on a loaded board segfaults later; `pcbnew.ImportSpecctraSES`
  returns False (needs the editor); BOX2I.Merge in a Python loop corrupts the heap.
- Cause:   pcbnew 7's SWIG ownership; the SES importer is tied to the GUI frame.
- Fix:     route.py cuts tracks out of the file text before loading (`load_bare`) and imports
  the SES itself (`import_ses`). No test: needs KiCad; `make -C hardware/brdstepper_mesa pcb route`
  exercises it and DRC checks the result.
## 2026-10-28  OpenSCAD: "may not be a valid 2-manifold" from a tangent counterbore
- Area:    hardware/teststand/teststand.scad (the motor brackets)
- Status:  Fixed
- Symptom: the X and Z motor brackets exported with "Object may not be a
  valid 2-manifold"; removing the motor's cuts didn't help.
- Cause:   a bolt's counterbore (Ø16) exactly tangent to another face (a
  gusset's side, the plate's bottom edge): CGAL leaves an edge shared by
  two solids.
- Fix:     moved the bolts so nothing is tangent. Also: OpenSCAD 2021's
  ASCII STL of printed threads is huge (64 MB for the set); `--export-format
  binstl` and 12 slices a pitch make it 11 MB.

## 2026-10-29  LinuxCNC lathes: M2 puts the plane back to G17
- Area:    webui/mill (lathe programs, the wizards)
- Status:  Note
- Symptom: after a lathe program's M2 the modal state shows G17, though the
  INI's RS274NGC_STARTUP_CODE starts with G18 (G7 stays).
- Cause:   M2/M30 reset the plane (LinuxCNC's documented M2 behaviour).
- Fix:     every lathe program states G18 (and G7/G8) in its first lines:
  the wizards and the demo do.

## 2026-10-29  millweb preview: a lathe's program timed at 0.1 mm/min
- Area:    webui/mill/server/preview.py (Canon._feed)
- Status:  Fixed
- Symptom: a lathe program's remaining time read 44 h: its F0.1 (G95, mm a
  turn) was timed as mm/min; G76's passes, with no F at all, at the last F.
- Cause:   the canon gets F and the motion, not the feed mode or the spindle
  sync; the interpreter's line state has feed_mode (950: G95), speed (the S
  word: rpm, or m/min with G96, gcodes[13] 960), not the block's words.
- Fix:     G95: F x rpm (G96: from the cutting speed at the move's
  diameter, the spindle's max at most); G33 / G76 lines: their pitch (K / P,
  read from the file's text, by line number from 1, as the canon numbers
  them) x rpm. The test program: 42 s estimated, 50 s run in LinuxCNC.

## 2026-10-29  A STEP assembly as millweb model parts (tools/step2parts.py)
- Area:    webui/mill/tools/step2parts.py
- Status:  Note
- Symptom: gmsh (with OCC) meshed the Emco Compact 5's 19 MB STEP in 8.5 min
  and then stopped on one bad face ("1D mesh not a closed loop").
- Cause:   gmsh builds a real FE surface mesh, face by face.
- Fix:     OpenCASCADE's own tessellator (BRepMesh, the OCP wheel:
  pip install cadquery-ocp; it installs for the python3 pip runs, here
  3.13) and the XCAF tree for names and placements: 1 min, no failures.
  Leaving out fasteners and what is inside covers took the parts from 17 MB
  to 5.7 MB (in under millweb's 5-6 MB a file).

## 2026-10-29  millweb machine.hal: a stock comp loaded twice
- Area:    webui/mill/server/machineconf.py (generate)
- Status:  Fixed
- Symptom: a machine with an inverted E-STOP input and an inverted probe (or
  now an stmbl spindle, an inverted turret index) wrote `loadrt not names=…`
  twice; LinuxCNC refuses the second load of a module.
- Cause:   each feature loaded its own `not` / `and2` instance.
- Fix:     generate() collects the names= comps and loads each module once,
  with all its names, before the first net.

## 2026-10-29  Lathe turret: M6 to a tool not in tool.tbl waits forever
- Area:    linuxcnc/lathe (lathe.turret), LinuxCNC iocontrol
- Status:  Known
- Symptom: `T2 M6` with no T2 line in tool.tbl: the turret doesn't move, the
  MDI never finishes (the rest of the changes work).
- Cause:   LinuxCNC's tool table: a T it doesn't have is not prepared.
- Fix:     every station's tool needs a line in tool.tbl (the lathe's Tools
  page writes them).

## 2026-10-29  stmbl spindle: the index without a sensor
- Area:    linuxcnc/lathe (lathe.spindle)
- Status:  Note
- Symptom: threading passes would not line up with a belt ratio like 1.5.
- Cause:   without an index sensor the index is the motor's zero angle,
  which is a fixed spindle angle only when the ratio is a whole number.
- Fix:     set `spindle.index_sensor` (one pulse a spindle turn) for other
  ratios.

## 2026-10-30  Lathe tool orientation Q drawn mirrored
- Area:    webui/mill/js/lathe.js (the tool's drawing), the simulated tools
- Status:  Fixed
- Symptom: an outside turning tool needed Q3 to look right in millweb;
  LinuxCNC (G41/G42, AXIS) means Q2 for it.
- Cause:   my orientation table swapped X and Z against LinuxCNC's.
  glcanon.py lathe_shapes is the reference: the nose's centre is at
  r·(dx, dz) from the controlled point (Q2: (1, 1)).
- Fix:     stock.js's toolShape follows glcanon.py (the edges from I, J as
  AXIS draws them); the view draws its outline; the demo tools are Q2 (turning,
  grooving), Q6 (thread), Q3 (boring bar), Q7 (drill).

## 2026-10-30  Material removal: a thread in a turned section
- Area:    webui/mill/js/stock.js
- Status:  Workaround
- Symptom: threading passes turned the thread down to its minor Ø; pulling
  the insert straight out of the groove read as a G0 into the stock.
- Cause:   the stock is axisymmetric (rings along Z): a helix isn't.
- Fix:     a 60° insert's passes along Z keep the major Ø and record the
  depth (half the groove's volume taken); moving out over a thread cuts
  nothing. Programs threading with another insert are cut as turning.

## 2026-10-30  Live preview before the first status: machine coordinates
- Area:    webui/mill/server/millweb.py (preview)
- Status:  Known
- Symptom: a program asked for before millweb has LinuxCNC's first status
  came back with the work offset in it (X440 Z-195 for X15 Z0).
- Cause:   the preview takes out the G5x + G92 from millweb's state, empty
  until the first poll.
- Fix:     none needed for the console (it asks after it has the status);
  a test client waits for g5x first.

## 2026-10-30  GUI sim suite: "the footer's line opens the last again"
- Area:    webui/mill/test/gui/sim_suite.js (messages case)
- Status:  Fixed
- Symptom: fails alone and in the full run (51/52), also on the commit
  before the material removal work: during its 10.5 s wait an "M1
  optional stop" message becomes the last one, so the footer opens that.
- Cause:   the simulation starts with its demo program running; it reached
  its M1 while the case waited, and that became the last message.
- Fix:     the case stops the program first (stop(t)).

## 2026-10-30  Mill material removal: a fixture as its bounding box
- Area:    webui/mill/js/mstock.js, millrem.js (fixtures)
- Status:  Fixed
- Symptom: every drilled hole in the demo bracket hit "the vise".
- Cause:   the vise's bounding box spans the gap between its jaws, where
  the stock sits.
- Fix:     fixtures as a height map (a built-in's boxes one by one, a model
  from its triangles); a move's tool (from its tip) and holder (from the
  stick-out) checked against the cells under them, at the lowest the tool
  is over each (a plunge: its bottom, not its start).

## 2026-10-30  Mill material removal: the holder's ring made short moves slow
- Area:    webui/mill/js/mstock.js (cut)
- Status:  Fixed
- Symptom: 60 000 0.1 mm moves took 7.5 s to check.
- Cause:   every move scanned the holder's radius (Ø6 tool, Ø26 holder: 19x
  the cells) for the holder's check.
- Fix:     the holder's ring only when its bottom can be below the stock's
  top: 0.8 s.

## 2026-10-30  Mill material removal: the cut stock slowed the view to 4 fps
- Area:    webui/mill/js/millrem.js (millRemMesh)
- Status:  Fixed
- Symptom: with the cut stock shown, the headless browser (software
  rendering) drew 4.5 frames a second; the simulation's clock (dt capped
  at 0.1 s a frame) fell behind and timing tests failed (single block).
- Cause:   the surface drawn at the check's 0.25 mm cells: 150 000 points,
  300 000 triangles, re-uploaded and its normals recomputed whole.
- Fix:     drawn coarser than cut (a point the lowest of the cells under
  it, at most 40 000), halved while frames take over 50 ms; only the rows a
  cut changed are updated, normals from the heights. 20 fps there, 40
  without it.

## 2026-10-30  LinuxCNC 2.9's joint status has no actual_position
- Area:    webui/mill/server/machine.py (an arm's status)
- Status:  Fixed
- Symptom: with an arm, millweb sent no status at all (the poll raised).
- Cause:   stat.joint[n] has `input` (the joint's feedback) and `output`,
  not `actual_position` (that is stat's, the axes').
- Fix:     `input`; the test stand-in (fake_linuxcnc) has the real keys.

## 2026-10-30  Merging the robot branch: two copies of the drive's build
- Area:    host/arm/Makefile, host/lcnc/Makefile
- Status:  Note
- Symptom: after the merge host/arm (the arm's drive library) didn't build:
  stmblcan_bus.h not found.
- Cause:   the arm builds the drive from its own source list, a copy of
  host/lcnc's; this branch had added the CAN bus, firmware staging and the
  console to host/lcnc's (sim_api.c needs them).
- Fix:     host/arm/Makefile has host/lcnc's sources and flags again. A
  change to one wants the other (or one shared list).

## 2026-10-31  An arm's model limits are offsets from theta0
- Area:    webui/mill/js/arm.js (the simulation's joint limits)
- Status:  Fixed
- Symptom: the simulated arm refused every pose of the demo program: "out
  of the arm's reach or its joints' limits"; J2 at -86 deg read as below
  its -60 limit.
- Cause:   arm_sim's .arm `limits` are on its q (offsets from theta0);
  with `joints theta` (vis3d, LinuxCNC) the joint values include theta0
  (J2's -90).
- Fix:     the model's limits moved by theta0 when the joints are the DH
  theta; live, LinuxCNC's own [JOINT_n] limits.

## 2026-10-31  An arm's model files: two names for one file
- Area:    webui/mill/server/machine.py (arm_model), js/armmodel.js
- Status:  Fixed
- Symptom: with the cell elsewhere than the model (hwtest/arcmate-sim's,
  a copy in /tmp), the browser missed the tool table: "not in the model's
  files".
- Cause:   files are named by their path from the model's folder; an
  include resolved from another folder gives another, equally valid,
  relative path (../../../../../../home/... against ../../../host/...),
  and the browser can't tell without the server's absolute paths.
- Fix:     the server writes every include and mesh in the texts as
  @<name>, the bundle's own name for the file; the browser takes @names
  as they are.

## 2026-10-31  An arm's Tools page: Mount buttons stayed disabled
- Area:    webui/mill/js/arm.js (armRenderTools)
- Status:  Fixed
- Symptom: test-gui-arm failed now and then: clicking "Mount T2" timed
  out after T1 M6 although the machine was idle again.
- Cause:   the changer table was drawn when the Tools page opened or the
  tool table changed; drawn while T1 M6 ran, its buttons stayed disabled.
- Fix:     the joints panel's 20 Hz update draws the table again when
  busy/idle, the mounted tool or the changer's fault changes.

## 2026-10-31  An arm's TOOL-frame jog is an MDI move
- Area:    webui/mill/server/machine.py (_jog_tool)
- Status:  Note
- Symptom: LinuxCNC has no tool-frame jog: teleop jogs X..C in the
  world frame only.
- Cause:   by design (motion's teleop).
- Fix:     the server works the target out from the commanded pose
  (R = Rz(C) Ry(B) Rx(A)) and sends one `G53 G1 X Y Z A B C F`; held, it
  goes to the [AXIS_*] limits along the line (a turn: 45°) and jog_stop or
  the deadman aborts it. A turn keeps the tool point, but LinuxCNC moves
  A B C linearly, so between the ends the orientation is the A B C line's,
  not an exact turn about the tool axis. A B C wrap to within 180° of the
  current values.

## 2026-10-31  The arm's M6 went to the docks in work coordinates
- Area:    hwtest/arcmate-sim/toolchange.ngc (and the generated run/toolchange.ngc)
- Status:  Fixed
- Symptom: with a G54 offset active (test/machine's linuxcnc.var: Z -195),
  T1 M6 moved to the wrong place and never locked the tool.
- Cause:   the dock and approach moves were `G90 G1 X#<_dk..>`: work
  coordinates, while armtool's dock positions are machine positions.
- Fix:     `G53 G1` for every dock move; the example's TOOL_READY too.

## 2026-10-31  Record point wrote machine coordinates as a plain G1
- Area:    webui/mill/server/machine.py (cmd_teach_record)
- Status:  Fixed
- Symptom: a taught point replayed from teach.ngc landed off by the work
  offset.
- Cause:   it wrote stat.actual_position (machine) into a G1 line, which a
  program reads in the work coordinates.
- Fix:     it records actual - G5x - G92. The file is now a program (header,
  points, M2): LinuxCNC refuses a file without M2 or %.

## 2026-10-31  Mount with TOOL_READY: "a program or MDI is running"
- Area:    webui/mill/js/arm.js (armMount)
- Status:  Fixed
- Symptom: with [ARM6HMI] TOOL_READY set, Mount moved to the ready pose
  and never changed the tool.
- Cause:   the console sent the ready move and T<n> M6 back to back; millweb
  refuses MDI while one runs.
- Fix:     the ready move with wait (op mdi {wait: true}), then M6.

## 2026-10-31  machine.json → arm: the first tool.tbl was a mill's
- Area:    webui/mill/server/machineconf.py (write_run, init)
- Status:  Fixed
- Symptom: a new arm machine had `T1 P1 D6.0 ;6 mm endmill` only, so T2 M6
  failed ("tool not found").
- Cause:   init() wrote the default tool.tbl before any configuration was
  made.
- Fix:     tool.tbl is written with the first generated configuration; an
  arm's is its changer's tools (generate's `tool.tbl.init`). An existing
  tool.tbl is kept (switching a mill to an arm keeps the mill's: edit it).

## 2026-10-31  An arm's enabling switch: jog-inhibit, and MDI jogs
- Area:    webui/mill/server/machineconf.py (generate_arm), millweb.py
- Status:  Note
- Symptom: LinuxCNC 2.9's motion.jog-inhibit / jog-stop stop teleop and
  joint jogs, but not the console's TOOL-frame jog (an MDI move).
- Cause:   by design: jog pins act on jogs only.
- Fix:     released, millweb aborts its tool-frame move and refuses new
  jogs; `arm.enable.hold_all` adds motion.feed-inhibit for every move.

## 2026-10-31  Merge of claude/portal-dynamics: pos_advance one rt cycle too long
- Area:    conf/template/sserial.txt, can.txt, sserial_dummy.txt (sserial0/can0.pos_advance)
- Status:  Fixed (simulated; to be confirmed on a real drive)
- Symptom: after the merge, LinuxCNC's following error on host/mill's
  CN 720 grew from ~5 to ~36 um on a 0.6 s move, the feedback *ahead* of
  the command by ~0.2 ms x the speed.
- Cause:   pos_advance (0.8 ms) was tuned while idx_home0 ran after linrev0,
  which made the reported position one rt cycle (0.2 ms) old. The index
  homing fix (2026-10-17: idx_home0.rt_prio 2.05, before linrev0) made it
  fresh, so the same advance over-compensates.
- Fix:     pos_advance 0.0006 on both links. mill_move is back at 6 / 9 / 3 um
  (the portal branch had 4.7 / 7.1 / 2.5).

## 2026-10-31  Merge: probe autophasing takes ~2 s on the ironless linear axis
- Area:    host/tests/linear_ref_mark, linear_periodic_marks, acc_ff_linear (examples/linear_axis.conf)
- Status:  Fixed (tests)
- Symptom: the linear-axis tests from the portal branch jogged while the
  drive was still phasing (fb_switch0.current_com_pos 6): the carriage went
  the wrong way and missed the reference mark by 50 mm.
- Cause:   they were written for align phasing; this branch's default is
  probe phasing (fb_switch0.phase_mode 1), which needs ~1.9 s here. The
  drive takes motion commands while still phasing and loses them.
- Fix:     the tests wait 2.5 s after enable. The drive accepting moves
  while phasing is a known behaviour (LinuxCNC trips its following error).

## 2026-10-31  Merge: the acceleration feed-forward bypassed the quick stop
- Area:    conf/template/sserial.txt
- Status:  Fixed
- Symptom: bus_regen_chopper: the bus reached 360 V (limit 356) on a stop.
- Cause:   the portal branch's `pid0.acc_ext_cmd = rev0.out_dd` overrode
  pid.txt's `pid0.acc_ext_cmd = qstop0.acc_out`: a quick stop's
  deceleration plan lost its acceleration term.
- Fix:     `qstop0.acc_in = rev0.out_dd`; qstop passes it through when idle.

## 2026-10-31  Merge: portal tests on this branch's HV-board model
- Area:    host/hw/hv.c (simulation), host/portal/tests
- Status:  Open (the portal tests' limits widened)
- Symptom: portal_move's contour error 127 um (portal branch: 60), the
  racking test's far-rail current 1.06 (1.05); portal_momentum faulted.
- Cause:   (momentum) the second 0.5 s move trips a drive's position error on
  the portal branch too; there the carriage then coasted and the test
  passed anyway, here the dynamic brake stops it. (move, racking) the
  difference is all in the simulated HV board: the portal branch's
  host/hw/hv.c reproduces its numbers exactly with this branch's firmware.
  Not isolated further (current mode, so not the voltage-mode clamp).
- Fix:     momentum: 0.6 s moves, and it now checks for no fault. move:
  econt < 150; racking: far rail < 1.1 (the near rail > 1.25 unchanged).

## 2026-10-31  HSM 400U sim: 600 V motors on stmbl's bus run out of voltage
- Area:    host/mill (machine/hsm400u*), hwtest/hsm400u-sim
- Status:  Note (simulated, guessed motor data)
- Symptom: the simulated HSM 400U's X rapid follows at 28 m/min, lags a
  quarter millimetre at 30 and trips (position error) from 32 m/min; C's
  90 deg in 1 s (169 deg/s peak) trips too.
- Cause:   its Siemens servos are wound for a 600 V DC link (kE ~330 V at
  3000 rpm, guessed); stmbl's bus is ~325 V (230 V mains rectified), so the
  voltage runs out at ~1750 rpm.
- Fix:     none in software: plan the rapids for it (28 m/min, A 85 / C
  125 deg/s as hwtest/hsm400u-sim's joint limits) or a 380 V bus (~36 m/min;
  the drive's conf0.high_dc_volt / max_dc_volt must be raised, else it
  scales its current to nothing: hsm400u/bus380.conf). The real kE (motor
  nameplate) decides.

## 2026-10-31  mill_sim scripts: the test runner's indexes are 1-based
- Area:    host/tests/run_tests.py (PIN[n] in @expect)
- Status:  Note
- Symptom: new tests compared the wrong printed value.
- Cause:   PIN[1] is the first value printed, PIN (no index) the last.
- Fix:     wrote them 1-based.

## 2026-11-01  LinuxCNC: G64 P without Q joins short lines (block-rate tests)
- Area:    `hwtest/hsm400u-sim/hsm_blocks.py`, any block-rate benchmark
- Status:  Note
- Symptom: 0.01 mm lines ran at the full 8000 mm/min, 13,333 lines/s at a
  1 kHz servo, faster than the planner can take segments.
- Cause:   with Q not given, Q equals P, so the naive CAM detector joins
  lines that lie within Q of one straight line before planning.
- Fix:     use `G64 P.. Q0` to measure the planner's own rate (about one
  segment per servo cycle: ~980 lines/s at 1 kHz, 1000-1500 at 2 kHz).

## 2026-11-01  LinuxCNC: 0.1 mm lines at 1 kHz run slower than shorter ones
- Area:    LinuxCNC 2.9 trajectory planner, `hwtest/hsm400u-sim/hsm_blocks.py`
- Status:  Open
- Symptom: a circle R 20 of 0.1 mm lines at F8000, `G64 P0.01 Q0`, 1 kHz
  servo: 564 lines/s (3383 mm/min) and 21 um off the path. 0.05 mm lines
  reach 980 lines/s; at 2 kHz, 0.1 mm lines run at full feed.
- Cause:   not found; probably where a segment lasts about one servo cycle
  and the planner's blending stops working.
- Fix:     -

## 2026-11-01  xyzbc-trt-kins: world Z is the gauge line; z-offset is below the rot point
- Area:    `hwtest/hsm400u-sim/hsm.hal`, `host/mill/millcore.c` (trtbc)
- Status:  Note
- Symptom: with `tool-offset` 100, B 0 C 0, world X Y Z equal the joints:
  the tool length does not show in the world position.
- Cause:   trtfuncs.c adds tool-offset to z-offset on both sides of the
  transform, so it only moves the B pivot (to z-rot-point + z-offset +
  tool-offset in world coordinates). x/y-rot-point place the C axis,
  x/z-offset the B axis relative to it.
- Fix:     the HSM sim uses `trtbc 200 160 -450 0 -80 100`: the pallet face
  at world Z -350 for the 100 mm tool. A real config feeds tool-offset from
  the tool length and programs with G43.

## 2026-11-01  mill_sim: a 5 kHz servo period faults before the drives sync
- Area:    `host/mill/millcore.c` (mccore_servo), the simulated drives' sserial
- Status:  Open
- Symptom: `servo 0.2` (with vel_int0.cmd_freq 5000): `lcnc 1; run 0.3`
  ends at t = 98 s with fault 1, fault_code 1; 4 kHz (0.25 ms) works.
- Cause:   not found. 5 kHz puts one packet in every simulated rt cycle;
  probably the simulated sserial's new-packet detection or the offset sync
  (need_off) never completes.
- Fix:     - (5 kHz doesn't fit the hardware budget either: docs/servo-timing.md)

## 2026-11-01  Parallel scan readers: shared scratch file names mixed two editions
- Area:    docs/ctxtwin (text versions of the scanned manuals), agent tooling
- Status:  Fixed
- Symptom: `docs/ctxtwin/operating/09d_parameters_mcodes_plc.md` (German
  edition) had the English edition's AG1 rows 7107-7250 (and some AG2 rows)
  in place of its own 6850-7250, in the English table layout.
- Cause:   parallel readers wrote page notes to the same scratch names
  (p1.md ... p4.md) and picked up each other's.
- Fix:     rows 6850-7250 re-transcribed from the German PDF pages 1-6;
  every chapter-9 file checked for the other edition's row format (none
  left). Next time: give each reader its own scratch folder.

## 2026-11-01  LinuxCNC runs DISPLAY's first word with "-ini FILE" right after it
- Area:    `hwtest/timing/servo_load.py` (its own DISPLAY), any `[DISPLAY] DISPLAY = prog args`
- Status:  Workaround
- Symptom: `DISPLAY = python3 /path/servo_load.py --display`: LinuxCNC exited
  at once, "Unknown option: -n" from python3, nothing in linuxcnc.log (the
  script redirects its output to /tmp/linuxcnc.debug.* when there's no tty).
- Cause:   the linuxcnc script starts `$DISPLAY_PROGRAM -ini $INIFILE <the
  rest>`: python3 got `-ini` (= -i -n ...) before the script's path.
- Fix:     a wrapper script (`display.sh: exec python3 servo_load.py --display "$@"`)
  as DISPLAY. To see a silent failure: `script -qc 'linuxcnc x.ini' /dev/null`.

## 2026-11-01  millweb: the server's event replaces the page's own message
- Area:    `webui/mill/js/sceneui.js`, `server/millweb.py` (op_scene_import), test/gui/live_suite.js
- Status:  Fixed
- Symptom: live suite "CAM scene": `msgHas("Imported scenes/...")` failed
  although the import worked; the footer showed "Imported the scene ...".
- Cause:   millweb's event (broadcast before the reply) and the page's own
  message both go to the footer line; the reply's came second and lost to
  the event, or the other way round, depending on timing.
- Fix:     both start "Imported <folder>: ..." (one text either way).

## 2026-11-01  Sim GUI suite: two timing cases fail when the live suite runs beside it
- Area:    `webui/mill/test/gui/sim_suite.js` ("cycle: stop, start, feed hold...", "feed hold lifts Z 5 mm")
- Status:  Note
- Symptom: 55/57 with LinuxCNC + the live suite running in parallel on the same
  machine; both pass alone (and the whole suite passed 56/56 earlier).
- Cause:   they check where the simulated tool is a set time after a hold or a
  single block: a loaded CPU drops the page's frames and the sim lags.
- Fix:     run the GUI suites one at a time (as make check-all does).


## 2026-11-01  Material removal: the quick check on a merged path differs from every move
- Area:    `webui/mill/js/millrem.js` (millCheck vs millFullSim), `server/preview.py` (PREVIEW_SEGS)
- Status:  Fixed
- Symptom: a 6.2 MB CAM program (507 726 moves): the Preflight's quick check
  said 2 crash risks; the full simulation, every move on 0.25 mm cells, 1
  (six G0 moves into uncut stock at slot ends, odd-slots floors).
- Cause:   past PREVIEW_SEGS the preview merges neighbouring moves (stride 8
  here), so a rapid and the feed after it become one straight segment, and
  the quick check runs on 0.9 mm cells (250 000 over a 500 x 400 plate).
- Fix:     "Run the full simulation" (program_get full: no merging, up to
  PREVIEW_FULL_SEGS) for the verdict; the Simulated tick marks a program
  that had it. 2026-11-02: the relieved export (334 146 moves, stride 4)
  gave 4 false "cuts into the part": a merged arc's chord (countersink
  helices) straight across the part; every move: clean. On a merged path
  the quick check's crash risks are now "possibly: ..." (warn, "N TO
  VERIFY", the Checked tick amber for them), pointing to the full simulation.

## 2026-11-01  A standalone preview script needs LinuxCNC running and no `python3 -I`
- Area:    `webui/mill/server/preview.py` used outside millweb
- Status:  Note
- Symptom: `python3 -I parse.py`: "the preview needs LinuxCNC's python";
  without -I but with no LinuxCNC running: SIGSEGV on the first T word.
- Cause:   -I ignores PYTHONPATH (rip-environment puts gcode.so there); the
  tool data is LinuxCNC's shared memory (see the entries of 2026-10-21).
- Fix:     run it inside `test/harness.py --ini-set EMCIO.TOOL_TABLE=<a table
  with the program's tools> -- python3 script.py`, polling linuxcnc.stat()
  once before gcode.parse.
## 2026-11-01  sserial0.reply_mode: answer packets from the USART idle interrupt
- Area:    `src/comps/sserial.c`, `shared/sserial_sync.h` (branch claude/drive-rt-speedup)
- Status:  Fixed behind the switch (benched 2026-11-02; still default 0)
- Symptom: rt worst case 168.5 us of 200 under LinuxCNC, ~28 us of it the
  frt busy-waiting for a process-data packet's last bytes.
- Cause:   see "rt worst case 168.5 us" above.
- Fix:     `sserial0.reply_mode = 1`: the USART1 idle-line interrupt
  (priority 1) parses and answers each packet at its end; the frt keeps
  the timeout and the clock lock (a packet answered within the last frt
  period counts as late). Default 0 = as before. Bench plan:
  docs/drive-rt-speedup.md.
  Bench 2026-11-02 (drive 208535A65631, SEW CMP40M, 80ff3d23), 15 min
  smart-serial soaks at 300 mm/s, each PASS: frt max 33.8 -> 4.8 us, rt
  max 154.8 -> 140.8 us (with adc0.fast on in both); irq_count ~1000/s
  (907755 in the run), crc_error 0, phase still cycling, real_cmd_freq
  ~999.8 Hz in motion, ferror per cycle median 0.059 mm (0.053 without).
  Not yet: the hwtest suite.
  Found on the bench: discovery failed 16 of 24 times in mode 1 (LinuxCNC
  "Timeout trying to read config data in sserial_get_bytes"; mode 0 24/24).
  The link timeout (5 ms) is reset only by a parsed packet; discovery's
  packets come ms apart, and in mode 1 the frt doesn't parse, so it often
  timed out and dropped a packet (rxpos = bufferpos) between its last byte
  and the idle interrupt. Fixed: in mode 1 new bytes (the DMA's position
  moved) reset it (sserial_link_alive, shared/sserial_sync.h): 24 of 24.
  Tests: host test_adc_sum (the rule), hwtest/timing/sserial_discovery.sh
  (fails 8/24 without).
  2 kHz (servo_rate.py, Pi 4 + 7C81 SPI, both switches on): 500 us fits
  (servo max 223 us + 150 us exchange = 75 %), 333 us doesn't (115 %), no
  sserial errors at any rate. A 15 min soak at 500 us (SOAK_SERVO_US=500,
  vel_int0.cmd_freq 2000) PASS, but the ferror per cycle median 0.084 mm
  against 0.059 at 1 kHz. pos_advance sweep at 2 kHz (8 min soaks):
  0.0001 0.178 mm, 0.0002 0.147, 0.0003 0.117, 0.0004 0.087, 0.0006 0.084
  (median per cycle): 0.03 mm per 0.1 ms = 300 mm/s x the mismatch, flat
  from 0.0004 on, so 0.0006 fits 2 kHz too; 2 kHz brings no gain here. The
  0.0004 run failed on hm2's "DoIt not cleared from previous servo thread":
  the 7C81 over SPI doesn't always finish the exchange in 500 us. Stay at
  1 kHz on the Pi 4 + SPI (both switches on: 0.059 mm).

## 2026-11-01  adc0.fast: sin/cos sums with uadd16, no float divisions
- Area:    `src/comps/adc.c`, `shared/adc_sum.h` (branch claude/drive-rt-speedup)
- Status:  Fixed behind the switch (benched 2026-11-02; still default 0)
- Symptom: adc0 ~44 us of the 200 us rt cycle.
- Cause:   per group two masked loops and 6 vdiv.f32 (14 cycles each) from
  V_DIFF's divisions.
- Fix:     `adc0.fast = 1`: sums bit-exact (uadd16, <= 16 samples a group),
  the voltage within 2e-6 V (host/tests/test_adc_sum.c); estimated 10-15 us
  less (the earlier ~30 us guess was high). Default 0 until benched.
  Bench 2026-11-02 (drive 208535A65631, resolver): at rest adc0 50.0 ->
  32.8 us, rt 138.4 -> 114.7 us; sin/cos/res0.amp/pos the same within
  noise (40 readings each way). Soak (300 mm/s, 15 min, PASS): rt max
  172.8 -> 154.8 us, adc0 max 84.8 -> 62.0 us; ferror per cycle median
  0.080 -> 0.053 mm.

## 2026-11-01  QEMU runs unit tests as Cortex-M4F code (host/m4)
- Area:    `host/m4` (Makefile, start.c), QEMU 8.2 `mps2-an386`
- Status:  Note
- Symptom: the host build of test_adc_sum takes adc_sum.h's portable C
  path; the firmware's uadd16 and single-precision FPU went untested. The
  first QEMU run hard-faulted at the first float instruction.
- Cause:   newlib's rdimon crt0 has no vector table and leaves the FPU off
  (CPACR); QEMU's M-profile boards take SP and PC from address 0.
- Fix:     start.c: a 2-entry vector table at 0 and a reset that sets
  CPACR CP10/CP11 before `_start`; m4.ld is the toolchain's default script
  relinked at 0 with `.vectors` first. `make -C host/m4 check` (in host
  check; skips without qemu-system-arm). QEMU is not cycle-accurate: it
  checks correctness, not timing. The real firmware doesn't boot on QEMU's
  STM32F405 (`olimex-stm32-h405`, blboot.elf + `-device loader` stmbl.elf):
  RCC is unimplemented, so SystemInit spins reading RCC_CR for HSE/PLL ready
  (tried: 20,000 reads in 8 s).


## 2026-11-02  KiCad 7's kicad-cli can't read KiCad 5 schematics (stmbl v4.0)
- Area:    `hw/kicad/v4.0/*.sch`, `hardware/kigen/legacy.py`, `hardware/stman`
- Status:  Workaround
- Symptom: `kicad-cli sch export netlist|pdf stmbl_4.0.sch`: "Failed to load
  schematic file" (also with a fixed sym-lib-table); only the GUI imports them.
- Fix:     `hardware/kigen/legacy.py` converts a legacy hierarchy + its cache
  library to .kicad_sch with the drawing kept; checked by comparing the
  exported netlist with stmbl's own (hw/kicad/v4.0/stmbl_4.0.net).

## 2026-11-02  Legacy schematics: field positions are before the symbol's transform
- Area:    `hardware/kigen/legacy.py` (sheet_sexp)
- Status:  Fixed
- Symptom: converted sheets: references and values of rotated or mirrored
  parts on the wrong side (e.g. above instead of below an SN65176B).
- Cause:   a KiCad 5 file stores a field's offset from its symbol before the
  symbol's transform: on the sheet it is T x offset with T the "1 0 0 -1"
  matrix (measured on stmbl v4.0's plots); KiCad 7 stores it on the sheet and
  turns and justifies the text itself.
- Fix:     the converter applies T to the offset, keeps the H/V angle and
  justification as stored.

## 2026-11-02  Multi-unit symbols: KiCad 7 lists a shared pin once per placed unit
- Area:    `hardware/kigen/legacy.py` (COMMON_UNIT), stmbl's LM358 (U6, U7)
- Status:  Workaround
- Symptom: KiCad 7's netlist had "unconnected-(U6A-V+-Pad8)" beside the real
  V+ net: unit A's copy of the op-amp's supply pins (unit 0 in KiCad 5), not
  wired on the sheet.
- Fix:     COMMON_UNIT puts the shared pins on the unit the drawing wires them
  on (LM358: unit 2). stmbl's 2018 netlist has the same pins twice too
  (gen/check.py KNOWN).

## 2026-11-02  pcbnew 7 Python: copying from one board into another corrupts the heap
- Area:    `hardware/stman/gen/pcb.py` (stmbl v4.0's footprints into stman's board)
- Status:  Workaround
- Symptom: "malloc(): unaligned tcache chunk detected" / abort, reported at an
  unrelated later call (KIID_PATH's constructor).
- Cause:   any of: `Duplicate()` of an item of the loaded board added to a new
  board; `BOX2I.Merge()` in a loop over a footprint's courtyard items; pads of
  a copied footprint still pointing at the other board's nets.
- Fix:     `pcbnew.FOOTPRINT(other)` (the copy constructor), new PCB_SHAPEs
  of the same geometry for the outline, courtyards from plain min/max of
  the items' boxes, pad nets set after `board.Add(fp)` (`SetNetCode(0)`
  where there is none).

## 2026-11-02  stman: ACT4088 bucks replaced by LMR51420YF (pin numbers differ)
- Area:    `hardware/stman` supply sheet (U13, U27, U28)
- Status:  Note
- Symptom: stmbl's ACT4088 is end-of-life (and rated 30 V only).
- Cause:   —
- Fix:     LMR51420YDDCR, same SOT-23-6 but other pinout (ACT 1 SW 2 IN 3 EN
  4 FB 5 GND 6 BST -> LMR 2 SW 3 VIN 5 EN 4 FB 1 GND 6 CB). `gen/build.py`
  renumbers the copied symbol's pins so stmbl's drawing stays; VFB is 0.6 V
  (not 0.81 V), so the lower divider resistors change; LMR's EN must not
  float (R212/R213 to +24V, R214 pull-down on the MCU-driven U28 EN). It is
  synchronous: stmbl's catch diodes are not fitted. YF (forced PWM), not Y
  (PFM): PFM bursts at light load land in the analog band. Checked against
  datasheet SLUSEF6C. `gen/check.py` REGS checks the new nets.

## 2026-11-03  FANUC βiA128 encoder (A860-2020-T301): not known to work with `encf`
- Area:    `src/comps/encf.c`, FANUC βiS motors (notes in brdmaker/brdmot)
- Status:  Open (frame decoded on the bench 2026-11-04; the driver is still to do)
- Symptom: none yet (not tested). `encf` was written for the αA64
  (A860-0360): request on the Z pair, 76-bit reply at 1.024 Mbit/s, CRC-5.
- Cause:   the i-series βiA128 may use another request or frame. FANUC's
  αi/αCi motor manuals list only one data pair on the i-series pulsecoder
  connector (RD/*RD, no REQ/*REQ), while the αA64 has separate SD and REQ
  pairs. So the i-series link is free-running or half-duplex on RD, and
  `encf`'s request on the Z pair can't reach it as wired.
  Web (ExcessiveOverkill/universal-IRC-1, GPL Mesa firmware for FANUC
  R-2000iA "A64i/A128i" encoders): the 2-wire mode is half-duplex RS-485
  at ~2.72 Mbit/s, a UART request byte instead of a pulse, polled at
  8 kHz, reply with 16-bit position, 16-bit turns, 8-bit commutation.
  Bench 2026-11-04: on the owner's βiS motors only one pair (RD) is wired
  from the encoder to its connector; SD/REQ exist only as test pads inside.
  So these need a 1-pair mode; the 4-wire `encf` can't read them.
  2026-11-04: `fanuci` (src/comps/fanuci.c, docs/fanuci.md) is a probe for
  the 1-pair mode: configurable request, bit rate and polarity, raw dumps.
  Builds and host-tested, not yet run on hardware. Comp names must be
  letters only (create_hal_tbl.py): "fanuc1p" was refused.
  Bench 2026-11-04 (brdmot probe-log.md): 108 combinations (2.72/2.048/1.024
  Mbit/s × req 512/112/0 × tx_invert × idle, at 5/6.7/10 kHz): not a single
  edge captured. Not yet known whether the request reaches the line; next:
  analyzer on FB0 5/4, io0.fb0z, and an 8 µs α-style REQ pulse with the
  encoder's internal SD/XSD pads watched (does it default to 4-wire?).
  The requests are on the line (analyzer, 2026-11-04). fanuci now also
  polls from TIM7 at exactly 8 kHz (poll_hz), holds the driver 30 µs before
  the first request (first_lead_us), and can send N old-style REQ pulses
  first (pre_pulses): the three things universal-IRC-1 does that the first
  sweep didn't.
- Fix:     bench test plan in brdmaker/brdmot, encoders.md: α2/3000 (αA64) first
  to prove the wiring, then a βiA128 on the same cable; if it differs,
  record the FANUC CNC + βiSV 20 exchange and add a decoder with host tests.
  Bench 2026-11-04 (drive 208535A65631, `fanuci` 7362e582, encoder on
  FB0 5/4, 5 V and battery external): replies at 2.73 Mbit/s, 8.4 µs after
  the request, every poll at 6-10 kHz once woken (the first version, polled
  from rt/frt without the 30 µs first lead and with interrupts on, got no
  edge at all). Frame, 100 bits LSB first, five 16-bit words each followed
  by `110`: position 24 bit (bits 9-16 + 20-35), turns 16 bit (39-54),
  commutation 8 bit (58-65, = 1024·pos/2^24), CRC-5 poly 0x0B init 0 over
  bits 0-94 at 95-99 (600/600 ok). After a 5 V cycle it answers by itself;
  commutation is ~30° el. off until ≈160° mech is passed, the position is
  right at once (battery). Details and captures: brdmot probe-log.md.

## 2026-11-06  Absolute encoders: linrev counted turns from 0 at every boot
- Area:    `shared/comps/linrev.c`, new `shared/comps/mturn.c`, `src/comps/encf.c`,
           templates `mturn.txt` / `fanuc_mt.txt`, docs/absolute_encoders.md
- Status:  Fixed (simulation; not yet on a real drive)
- Symptom: a multi-turn absolute encoder (FANUC alpha, battery) gave LinuxCNC a
  position right only within one motor turn after every power-up.
- Cause:   linrev counts turns from quadrant crossings, starting at 0; the
  encoder's turn count was never used.
- Fix:     mturn loads linrev's turn count from the encoder's on the first good
  frame and checks it every cycle (modulo the counter width). abs_ok and the
  battery warning go to LinuxCNC on sserial in2 / in3: the input process data
  is at the 96-bit limit of older Mesa firmware, so no new field.

## 2026-11-06  mturn: the load was a turn off right after boot
- Area:    `shared/comps/mturn.c`
- Status:  Fixed
- Symptom: after a power cycle at 39.75 turns the position read one turn off
  (397.5 mm became 407.5 or a mismatch); at 37.25 turns it was right.
- Cause:   on the first rt cycle mturn's pos (idx_home0.pos_out, from
  fb_switch) can still be a cycle old (0), while the encoder's angle is
  already there; round((enc - pos)/2pi) then rounds the wrong way when the
  angle is past half a turn. A second bug: the check left out the turn the load
  added (rev_off), reading -2pi on the far half of a turn.
- Fix:     load only once pos agrees with the encoder within 90 deg (a mismatch
  after 50 check_time); the check adds rev_off*2pi. abs_power_cycle.test.

## 2026-11-06  Host: a --drive config with comment lines loads nothing
- Area:    `host/drive.c` (flashloadconf / loadconf of the --drive file)
- Status:  Known
- Symptom: `stmbl_host --drive x.conf` with `#` comment lines: no component
  loaded, every pin "not found" (looks like a broken build).
- Cause:   the simulated flash config is parsed as the drive's flash config,
  which has no comment lines; host/mill's machine configs (with comments) go
  through mill_sim's own loader.
- Fix:     keep --drive configs comment-free; put the description in the .test
  file (host/tests/abs/cn720_x_fanuc.conf).

## 2026-11-06  Merge setup-wizard: the hand turn (hv0.sim_turn) was undone
- Area:    `host/hw/hv.c`
- Status:  Fixed
- Symptom: after merging setup-wizard into mill-webui, sim_encoder_res failed:
  no index counts; hv0.sim_dist counted the turn but the shaft didn't move.
- Cause:   mill-webui's motor model keeps its position in ctx->upos / abs_pos and
  rewrites sim_pos from them each cycle; the wizard's hand turn moved only the
  sim_pos pin.
- Fix:     the hand turn moves upos and abs_pos too.

## 2026-11-06  Repo split: GUI, hardware and application parts moved to brdmot
- Area:    whole tree
- Status:  Note
- Symptom: (structure) the stmbl fork carried the web GUI, our hardware
  designs and machine-level LinuxCNC parts next to the GPL drive.
- Cause:   N/A.
- Fix:     moved with their history (git filter-repo) to the private
  brdmaker/brdmot: webui/, hardware/, linuxcnc/{arm*,vis3d,lathe,dynwiz,
  powerquota,pcomp}, hwtest/{arcmate-sim,portal-sim}, their docs, the lathe
  and quota unit tests and the burn-in quota test. brdmot has this repo as a
  submodule (stmbl/). host/Makefile no longer builds test_quota/test_lathe;
  hwtest/burnin-sim lost test-quota. Paths named in older entries here
  (webui/mill/..., hardware/...) are now in brdmot.

## 2026-11-06 Repo split commit picked up untracked build outputs

- Area:    git, linuxcnc/, hardware/
- Status:  Fixed
- Symptom: after the split (d20defb) `linuxcnc/arm*`, `lathe`, `powerquota` still existed with only `*.so/*.tmp/*.ver`, and `hardware/` held teststand STLs and KiCad `*.kicad_prl`.
- Cause:   those were ignored by `.gitignore` files inside the moved folders; `git rm` of the folders removed the ignore files too, so `git add -A` committed the leftovers.
- Fix:     removed them; module build outputs are ignored repo-wide now. Before `git add -A` after moving folders out, check `git status` for files that were only ignored by the moved `.gitignore`s.

## 2026-11-06 Merge mill-webui into master: hv.c's sim_abs_pos, two versions
- Area:    host/hw/hv.c
- Status:  Fixed
- Symptom: both branches had reworked the simulated shaft's absolute position: master
  as `upos - abs0` (with the induction motor model and sim_ext in mech_step), mill-webui
  as a separate `abs_pos` accumulator plus `sim_keep_pos` / `sim_off_move` (tests/abs).
- Fix:     master's hv.c; sim_keep_pos restores `upos` and sets `abs0 = upos - abs_pos`
  from the static memory, so sim_abs_pos keeps its place over a reset and sim_off_move
  moves both. Host check 1476/1478 (2 known TODO), tests/abs included.

## 2026-11-07  sserial on enc0 (router card): v3 pins in the first mod
- Area:    `src/comps/sserial.c` (second instance), `inc/hw/hw.h`
- Status:  Note
- Symptom: A second sserial instance with RX on USART3/PB11 and TX enable PB7
  would not hear enc0 on a v4.1 board, and drives the CMD port's transmitter.
- Cause:   PB10/PB11 USART3 are the v3 FB0 UART. On v4 (netlist hw/kicad/v4.0)
  enc0's pairs are: 1/2 = PD12, PC7, PC11 (driver enable PD11), 3/6 = PD13,
  PC8, PC10 (enable PD10), 4/5 = PD14, PC6, PC12 (enable PD15). PB7 is CMD_36E,
  the CMD port's TX driver. The TX DMA's `DMA_Mode = DMA_Priority_Low` (from
  upstream) is a typo with the same value as `DMA_Mode_Normal`.
- Fix:     Port table in sserial.c: port 1 = USART3 RX PC11 (DMA1 S1) on 1/2,
  TX PC10 (DMA1 S3) on 3/6, PD10 high, PD11/PD15 low: the CMD port's pairs, so
  the same cable to a Mesa port. sserialN on port N (`sserialN.port`). Typo
  fixed. Built on master's reply_mode (idle IRQ per port: USART1_IRQHandler,
  USART3_IRQHandler). Not yet run on hardware.
- 2026-11-07: enc1 added (port 2: USART3 RX PB11 on 1/2, TX PB10 on 4/5;
  enc1's 3/6 pair PE11/PB12/PB13 has no UART TX on the F405) and enc0 on
  USART6 (port 3: PC7/PC6, TX on 4/5) so enc0 and enc1 can run together.
  Ports and their USARTs: shared/sserial_port.h; a clash errors the later
  instance (host-tested).

## 2026-11-07  sserial: two instances can both busy-wait in one frt tick
- Area:    `src/comps/sserial.c` (process-data RPC, reply_mode 0)
- Status:  Workaround (conf/template/sserial_router.txt sets reply_mode 1)
- Symptom: none seen (no hardware run yet): a timing risk.
- Cause:   In reply_mode 0 each instance waits up to 5 bytes (~22 us at 2.5
  Mbaud) for the rest of a process-data frame. sserial1's host is not
  phase-locked to the card (io0.clock_scale follows sserial0), so both waits
  can fall in the same 50 us frt period.
- Fix:     The router template sets reply_mode 1 on both: each port's own
  idle-line interrupt (USART1, USART3) answers, and the frt does not wait.

## 2026-11-07  HAL: a comp without ctx shares its ctx address with the next one
- Area:    `shared/hal.c` (load_comp), anything that finds its own instance
- Status:  Note
- Symptom: sserial0 (host model) found itself as instance 1 and listened on
  port 1: CMD error at start in acc_ff_jump, mot_temp_fb.
- Cause:   ctx = &hal.ctxs[ctx_count]; a comp with ctx_size 0 doesn't advance
  ctx_count, so the next comp gets the same ctx pointer. Matching
  comp_insts[i].ctx == ctx_ptr hit the earlier comp.
- Fix:     Match `comp_insts[i].pin_insts == pin_ptr` (every comp has pins).
  Also in the host model: take the port's seq at load (nrt_init), not at the
  first rt, or the first packet is missed and the link starts in timeout.

## 2026-11-07  Session hook: LinuxCNC restore script moved away in the repo split
- Area:    `.claude/hooks/session-start.sh`, `hwtest/linuxcnc_restore.sh`
- Status:  Fixed
- Symptom: in a fresh cloud session LinuxCNC (/home/user/linuxcnc-2.9) was missing; /tmp/linuxcnc_restore.log:
  "failed to run command .../hwtest/arcmate-sim/linuxcnc_restore.sh: No such file".
- Cause:   the script went to brdmot with hwtest/arcmate-sim, but stmbl's own LinuxCNC tests (hwtest/*-sim,
  host/lcnc) and the archive (orphan branch linuxcnc-bin) are here.
- Fix:     hwtest/linuxcnc_restore.sh: restore, packages, the user lcnc, stmbl's modules (stmbl_sim, the arm,
  sserialterm, stmblcan); the hook runs it. brdmot's script calls this one through its submodule. No automated test:
  environment set-up, checked by running it.

## 2026-11-09 The machines' configs and models moved to brdmot
- Area:    hwtest/, host/mill, host/arm (repository layout)
- Status:  Note
- Symptom: older entries name `hwtest/mill-sim`, `hwtest/hsm400u-sim`, `hwtest/arcmate`, `host/mill/machine/cn720*.mill`,
  `hsm400u*`, `host/mill/HSM400U.md`, `runs.py`, `hsm_runs.py`, `RESULTS.md`, `host/mill/tests/hsm_*.test`,
  `host/arm/arcmate/`.
- Cause:   machine configs belong with the machines (brdmot), stmbl keeps the drive.
- Fix:     moved with their history to brdmot: `hwtest/cn720-sim` (was mill-sim), `hwtest/hsm400u-sim`, `hwtest/arcmate`,
  `sim/mill/...`, `sim/arm/arcmate`. stmbl's tests run on generic copies: `host/mill/machine/bridge*.mill` (the CN 720's
  data), `host/arm/arm6/` (the ARC Mate's), `host/tests/abs/mill_x_fanuc.conf`. `make -C host check` passes.

## 2026-11-10 The retrofit portal machines moved to brdmot
- Area:    host/portal/machine, host/portal/tests (repository layout)
- Status:  Note
- Symptom: older entries name `host/portal/machine/retrofit/...` and `portal_retrofit*.test`.
- Fix:     moved with their history to brdmot's `sim/portal/retrofit` and `sim/portal/tests` (`make sim-check` there).
  The gantry-link tests run on generic copies: `host/portal/machine/gantry/heavy_glink.portal` (laser3015's),
  `light_glink.portal` (pcbdrill's), `slow_glink.portal` (cmm's). `make -C host check` passes.

## 2026-11-10 Safety gaps found by comparing with the stmbl_freak fork
- Area:    stm32f303 (PVD, CSS)
- Status:  Fixed (unit tests + source checks); bench check open
- Symptom: (from the fork's analysis) no F3 undervoltage break (PVD) and no clock security (CSS): a sagging 3.3 V
  or a failed crystal left the bridge to chance. The other findings are fixed, see the 2026-11-10 and 2026-11-11
  entries (iabs, Break2, io4 rt_stop, appendconf; hal stop paths / F3 bridge off, F3 watchdog and ADC wait,
  ringbuf, iit).
- Cause:   inherited from upstream; FreaKontrol's fork (brdmaker/stmbl_freak, Eduard Kachur 2026-10) fixed it.
- Fix:     2026-11-11 (A5): the PVD (level 6, ~2.7 V) and a core lockup break TIM8 (SYSCFG_CFGR2 PVD_LOCK,
  LOCKUP_LOCK); io latches PVDO while enabled and reports the break as HV_UNDERVOLT_ERROR (22, new;
  STMBL_FW_VERSION 2, docs/firmware_versions.md) instead of HV_OVERCURRENT_HW. CSS on; its NMI clears CSSF and
  turns the bridge off before hal_error (the F3 then runs on HSI, the link with it, so the F4 sees
  HV_TIMEOUT_ERROR; the watchdog resets it). Tests: host/tests/test_f3_safety.c (PVD latch),
  check_safety_wiring.py (PVD, locks, CSS, NMI), check_faults.py (fault lists in step; soak.py lacked 19-21),
  tests/ebrake/estop_hv_undervolt.test (the F4 names 22 and turns the outputs off). Bench: a slow HV ramp down
  with the drive enabled should end in fault 22, not 16.

## 2026-11-10 F3 software overcurrent trip missed negative V/W currents
- Area:    stm32f303/src/comps/io.c, shared/iabs.h
- Status:  Fixed (host test; not yet seen on hardware)
- Symptom: `iabs = MAX3(ABS(iu), iv, iw)`: only U's magnitude, so a negative V or W current (e.g. V shorted to
  ground) never tripped HV_OVERCURRENT_PEAK / HV_OVERCURRENT_RMS; only the hardware comparators were left.
- Cause:   a missing ABS, inherited from upstream.
- Fix:     `phase_iabs()` (shared/iabs.h) takes the magnitude of all three. Test: host/tests/test_iabs.c
  (`make -C host check`; -V, -W and a lone -V fault failed before).

## 2026-11-10 Phase W's comparator never cut the PWM (TIM8 Break2 disabled)
- Area:    stm32f303/src/tim.c, stm32f303/src/main.c
- Status:  Fixed (source check); bench check open
- Symptom: COMP1 (phase W, PA1) is routed to TIM8 BKIN2 (OUTSEL 0100), but tim.c had
  `Break2State = TIM_BREAK2_DISABLE`: a phase W overcurrent only tripped the software check, a cycle or more late.
- Cause:   inherited from upstream.
- Fix:     Break2 enabled, filter 0xa as BKIN; MOE cleared by either break shows as HV_OVERCURRENT_HW as before.
  Test: host/tests/check_safety_wiring.py (every COMPx routed to a TIM8 break has it enabled; no simulator runs
  the F3's timer). Still to do on the bench (hwtest/suite): a W overcurrent trips, and no false trip from ringing
  at the comparator level (dac 1560).

## 2026-11-10 Brake stayed released when the F4's hal stopped (io4 had no rt_stop)
- Area:    src/comps/hw/io4.c, host/hw/io.c
- Status:  Fixed (host test + source check); bench check open
- Symptom: console `stop` or a hal fault while enabled: rt stops, PE4 (DIO0, fault0.mot_brake) kept its last
  level, so a released holding brake stayed released with the motor unpowered (a vertical axis could drop).
- Cause:   `io_comp_struct.rt_stop = 0`.
- Fix:     io4's rt_stop drives PE4 low and TIM9 CCR1/CCR2 (out1/out2) to 0; the host stand-in does the same to
  out0_state. Tests: host/tests/ebrake/hal_stop_brake.test (out0_state stayed 1 after `stop` before),
  host/tests/check_safety_wiring.py (io4's rt_stop resets PE4).

## 2026-11-10 appendconf could write past config[]
- Area:    src/config.c, host/drive.c, vibsensor/src/config.c, brdstepper/src/config.c, shared/conf_append.h
- Status:  Fixed
- Symptom: with the RAM config nearly full, `appendconf` wrote past `config[]` (15 kB on the F4) into whatever
  follows it in RAM; the other targets' versions truncated mid-line, and with a full config their
  `sizeof - strlen - 2` wrapped around to a huge count.
- Cause:   strncat's count is the room left, not the buffer size (`strncat(config, ptr, sizeof(config) - 1)`).
- Fix:     `conf_append()` (shared/conf_append.h) appends line + '\n' only if it fits whole, else prints
  "config full, not added" and leaves the config unchanged; all four targets use it. Test:
  host/tests/test_conf_append.c (canary past the buffer; overflowed before: glibc's fortify aborted).

## 2026-11-11 `make -j deploy` failed: stages raced each other
- Area:    Makefile (`deploy`)
- Status:  Fixed
- Symptom: `make -j8 deploy` from a clean tree: "No rule to make target 'obj_f3_boot/f3_boot.bin', needed by
  'f3.bin'", or, once that was ordered, undefined `HAL_TIM_*` when linking obj_hvf3/hvf3.elf.
- Cause:   `deploy: f3_boot f3 boot build binall` as prerequisites: with -j, binall ran before the f3_boot sub-make
  had made f3_boot.bin (no rule for it at the top level), and `f3` and build's `hv_firmware.o` ran the F3 sub-make
  into the same obj_hvf3/ at once.
- Fix:     `deploy` runs the stages one after another (each still parallel inside). Test: the CI firmware job runs
  `make -j"$(nproc)" deploy` from a clean checkout (.github/workflows/ci.yml); failed here before, three clean
  -j8 runs pass after.

## 2026-11-11 Overrun and interrupted-run stops skipped every rt_stop (F3 kept its PWM, F4 its brake output)
- Area:    shared/hal.c (`hal_run_rt`, `hal_run_frt`), stm32f303/src/main.c, stm32f303/src/comps/io.c
- Status:  Fixed (unit test + source check); bench check open
- Symptom: (from reading; stmbl_freak's A3) an rt or frt overrun (RT_TOO_LONG / FRT_TOO_LONG seen by the hal) or a
  run that never finished (MISC_ERROR) set RT_STOP without calling hal_stop, so no component's rt_stop ran: the
  F4's io4 brake output (fixed 2026-11-10) stayed as it was, and the F3, which had no rt_stop at all, kept TIM8
  switching its last compares with no current loop behind them.
- Cause:   the "// call stop" paths in hal.c only set the states; the F3's io had no rt_stop.
- Fix:     those paths call hal_stop (`hal_stop_with`), and the rt/frt loops stop calling components once the hal
  is stopped mid-run. The F3: io's rt_stop runs `bridge_off()` (MOE off, HV_EN low) and clears `enabled`, and
  the PWM interrupt calls `bridge_off()` on every tick while the rt is stopped. Tests: host/tests/test_hal_stop.c
  (the real hal.c, rt_stop/frt_stop on all six stop paths; four failed before), host/tests/check_safety_wiring.py
  (the F3 wiring). Bench: stop the F3 (`stop` on its USB console) while enabled, the phase current goes to 0.

## 2026-11-11 F3: no watchdog, and a stalled ADC DMA hung the rt for good
- Area:    stm32f303/src/main.c, stm32f303/src/comps/io.c, shared/f3_safety.h
- Status:  Fixed (unit test + source check); bench check open
- Symptom: (from reading; stmbl_freak's A4) io's rt waited `while(!(DMA1->ISR & DMA_ISR_TCIF1))` with no limit: a
  stalled ADC DMA hung the TIM8 interrupt with the bridge on. And the F3 had no watchdog to end any hang.
- Cause:   inherited from upstream.
- Fix:     `f3_wait_flags` gives up after F3_ADC_WAIT_POLLS (~60 us, under the 66.7 us rt) and the hal stops with
  MISC_ERROR (bridge off, see above). The F3 starts its IWDG (20 ms) before the main loop, fed only through
  `f3_wdog_may_feed`: while the rt runs or after a console `stop`; an error stop, a stuck interrupt or a hung main
  loop resets the F3 (it then comes back with the bridge off; the F4 sees the link drop). Tests:
  host/tests/test_f3_safety.c, host/tests/check_safety_wiring.py. Bench (hwtest/suite): no reset in normal running
  and under console traffic, a reset after `stop` is not expected, and an F3 hang (debugger halt aside) resets.

## 2026-11-11 ringbuf: the USB interrupt and the main loop both changed `len`
- Area:    shared/ringbuf.c, shared/ringbuf.h, src/syscalls.c, host/cdc_host.c
- Status:  Fixed
- Symptom: (from reading; stmbl_freak's A8) the console's RX buffer (`usb_rx_buf`, written in the USB interrupt)
  and the F4<->F3 text buffers: `len++` in the writer and `len--` in the reader are read-modify-writes, so one
  could be lost: bytes dropped, repeated or read before written, or the buffer stuck "full" or "empty". In the
  host stress test the reader got unwritten bytes within the first 50.
- Cause:   one shared length counter changed by both sides.
- Fix:     the writer owns `wr`, the reader owns `rd` (both mod 2 * bufsize, acquire/release), no shared field;
  `rb_len()` / `rb_free()` replace `.len`. Test: host/tests/test_ringbuf.c (a writer and a reader thread, 20 M
  bytes in order, no stall; failed before; ThreadSanitizer clean after).

## 2026-11-11 iit: NaN at max_cur 0, and a long time constant stalled short of its final value
- Area:    shared/comps/iit.c
- Status:  Fixed
- Symptom: (stmbl_freak's A9) with `max_cur` 0 (before conf0.max_ac_cur is set) `temp` was 0/0 = NaN, and stayed NaN
  (in the state) after max_cur was set: every limit compared against it was false. With max_time 600 s the
  estimate stalled at 41.55 instead of 42.5 C.
- Cause:   no guard on max_e (or high_temp <= amb_temp); a float state, whose per-period increment rounded away.
- Fix:     no model (temp = amb_temp, state 0) while max_e or high_temp - amb_temp is not > 0; the state is a double.
  Tests: host/tests/iit_guard.test, host/tests/iit_long.test (both failed before).

## 2026-11-11 encf: a noisy or broken line wrote past the 10-byte frame; request time wandered
- Area:    src/comps/encf.c (FANUC alpha, aA64: our alpha2/3000), shared/encf_frame.h
- Status:  Fixed (unit test + source check); bench check open
- Symptom: (from reading) the decoder turned each gap between edges into `bits` and set them without a limit: a
  long gap in a run of ones (a dropout, a broken cable) or too many edges wrote past `data.enc_data[10]` into the
  RAM after it, and its uint8_t bit count could wrap. Also (stmbl_freak 2963ea4, measured there on an alpha 3):
  the request for the next frame went out at the end of rt, after the decode, so the time the encoder latched its
  position wandered with the frame's bit pattern, ~1 us rms: 0.24 rad/s of velocity noise at 126 rad/s.
- Cause:   inherited from upstream.
- Fix:     the decoder is shared/encf_frame.h, bounded to the frame's 77 bits; rt copies the captures, sends the
  request at its start, then decodes the copy; the DMA re-arm waits for EN = 0 (bounded) and clears all its
  flags. Tests: host/tests/test_encf_frame.c (frames built with their CRC, 3 % rate error, timer wrap; long gaps
  and noise wrote past the frame before), host/tests/check_encf.py (request before decode). Bench: fbtest /
  velocity noise on the alpha2/3000 before and after. The fork's req_sync (request from the frt timer) not taken.

## 2026-11-11 yaskawa: noise wrote past the reply buffers and a bad reply's position was used
- Area:    src/comps/yaskawa.c (Yaskawa Sigma serial encoders: conf/sgmph-*.txt, sda_b.txt), shared/yaskawa_frame.h
- Status:  Fixed (unit test + source check); bench check open (the encoder noise being debugged now)
- Symptom: (from reading, and the open noise trouble on a Yaskawa axis) a noisy reply moved the axis: its position
  was used even when its CRC failed (crc_error only counted); a Manchester code error set `error` and the next
  lines set it back to 0. The decoder wrote bits without a limit: every good reply wrote its end flag one byte past
  `yaskawa_reply[14]`, a reply with no end flag (noise) wrote up to bit ~276 past `m_data[150]`, and it read one
  capture past the last. The capture input had no digital filter, so a spike was an edge.
- Cause:   an experimental driver from upstream.
- Fix:     shared/yaskawa_frame.h: a bounded decoder that rejects a reply with no sync, a code error, no end flag
  or too few bits, or a bad CRC; `yask_track` reports a bad reply as the last position moved on by the last step
  and raises `error` (fault0.mot_fb_error) only after more than `max_bad` (default 2) bad replies in a row. New
  pins: `max_bad`, `bad`, counters `err_short`, `err_sync`, `err_code`, `err_frame` (with crc_ok / crc_error),
  `ic_filter` (IC3F, default 2: ~48 ns; a half bit is 125 ns). DMA re-arms wait for EN = 0 and clear the right
  flags; the request wait is bounded. Tests: host/tests/test_yaskawa_frame.c under AddressSanitizer and UBSan
  (replies built with stuffing and CRC, jitter, timer wrap, a glitch, a reply with no end; the old decoder
  overflowed on a good reply and on the endless one), host/tests/check_yaskawa.py. Bench: watch the counters to
  see which noise it is; try ic_filter 3 (~95 ns) if err_code climbs.

## 2026-11-11 biquad / frf (from stmbl_freak): two things to know
- Area:    shared/comps/biquad.c, shared/comps/frf.c, conf/template/filters.txt, id_frf.txt
- Status:  Note
- Symptom: (1) a biquad low pass (type 2) at its default q 2 doubles the signal at its corner instead of -3 dB.
  (2) frf's two-mass fit reads the motor inertia ~25 % high in the simulator (0.000055 against 0.000044) at any
  sweep band, while the anti-resonance (14.7-14.9 against 15.0 Hz) and the load inertia (+12 %) are right.
- Cause:   (1) a biquad low pass has gain q at f0; q is shared with the notch. (2) the measured response falls
  off at high frequency, and the fit counts that as inertia.
- Fix:     (1) q 0.707 for a plain corner (noted in filters.txt, docs/motion_control.md; host/tests/biquad.test).
  (2) use frf for f_anti (conf0.j_lpf) and f_res (the notch), not for conf0.j; host/tests/frf_two_mass.test
  checks f_anti to 5 %, the inertias loosely.

## 2026-11-11 hv: state words wrote past hv_uid[3]; short HV link drops went unseen
- Area:    src/comps/hv.c, stm32f303/src/comps/ls.c, shared/hv_link.h, shared/common.h (f3_state_data_t)
- Status:  Fixed (unit test + source check); bench check open
- Symptom: (from reading) (1) every state word from the uid on went into hv_uid[a - 9] with no upper bound:
  fw_version (word 12) wrote hv_uid[3], one past the array, each time it came round. (2) (stmbl_freak d683d54) the
  F3 drops its gates after ~0.33 ms without packets, the F4 faults only after 3 rt ticks (0.6 ms): a short dropout
  stopped the bridge and the F4 never knew.
- Cause:   (1) a lower bound only, since fw_version (STMBL_FW_VERSION 1) was added after the uid. (2) the F3 kept
  its timeout count to itself.
- Fix:     (1) the uid words only. (2) the F3 sends its link-timeout ticks (state word link_to, part of
  STMBL_FW_VERSION 2); the F4 counts a rise while enabled in hv0.link_drops and holds HV_TIMEOUT_ERROR until the
  enable drops, unless the F3 reports a fault of its own (that code wins). Also `hv_verify` (from the fork): with
  the drive disabled, reads the F3 app back from its bootloader and lists the words that differ from the image
  the F4 carries. Tests: host/tests/test_hv_link.c, host/tests/check_hv.py (all five failed on the old code).
  Bench: hv_verify on a board left in its bootloader by a failed hv_update.

## 2026-11-11 The F3's io.c runs on the host; it found the PVD latch kept across a disable
- Area:    stm32f303/src/comps/io.c, host/f3sim/ (register stand-in), host/tests/test_f3_io.c
- Status:  Fixed
- Symptom: the F3 fixes of 2026-11-10/11 had only source checks (no simulator ran F3 code). Running the real io.c
  showed: after one PVD dip while enabled, every later TIM8 break (a real overcurrent too, after a disable and
  enable) was reported as HV_UNDERVOLT_ERROR (22).
- Cause:   the latch was cleared only in rt_stop, not on disable (my A5 change of the same day).
- Fix:     cleared on disable as well. host/tests/test_f3_io.c compiles the real io.c (bridge_off moved there from
  main.c) and hal.c against host/f3sim/stm32f3xx_hal.h: offsets, A1 on every phase and sign, A3 (any hal stop:
  MOE and HV_EN off, re-arm after restart), A4 (a stalled ADC DMA stops the hal, bridge off), A5 (16 / 22, the
  latch). Against the io.c before the fixes (332ade1) it fails A1 -V/-W and A3, and hangs at A4.

## 2026-11-11 LinuxCNC servo jitter and lost updates raise the following error a lot
- Area:    the drive's command path from smart-serial (sserial0 -> linrev / vel_int, the command interpolation of
  2026-10 "exact command interpolation"), host/main.c lcnc_jitter
- Status:  Workaround (2026-11-12: `vel_int0.sync = 1`, opt-in until the bench)
- Symptom: in the host simulation (tests/lcnc_jitter.test, burn-in axis at 100 rad/s), pid0.pos_error: steady
  updates 0.0006 rad; +-0.2 ms jitter 0.018; +-0.4 ms 0.041; 5 % of updates lost 0.038; 20 % lost 0.10. No faults.
  vel_int mode 1 (acceleration feedforward) with 5 % lost: 0.48 rad.
- Cause:   vel_int takes each update at its arrival: early or late by d moves the command by vel x d. A lost one
  leaves a 2.4 ms gap, past the 2 ms watchdog (mode 0 stops extrapolating); mode 1 takes the two periods' step
  as one period: twice the speed and an acceleration spike (the 0.48 rad).
- Fix:     vel_int0.sync 1: track LinuxCNC's grid (dead reckoning on the locked clock, phase pulled toward the
  arrivals by sync_k), place each update on it, count a gap's periods. With wd 0.003: 0.0019 / 0.0038 / 0.0013
  (mode 0 and 1). Rounding the arrival gap without the grid made mode 1 worse (a late then an early update are
  1.8 ms apart). Tests: tests/lcnc_jitter_sync.test and tests/lcnc_lost_mode1.test (both fail on the old
  vel_int); lcnc_jitter.test keeps sync 0's numbers. Also fixed: host lcnc_jitter reset LinuxCNC's grid phase.
  Bench: measure the Pi's servo jitter (latency-histogram), run with sync 1 and wd 0.003, then make it the
  default in conf/template/sserial.txt if it holds.

## 2026-11-09  Drive starts on a flat or charging bus (under-voltage start inhibit)
- Area:    `shared/comps/fault.c` (`start_dc_volt`, `start_time`, `bus_ok`, `uv_inhibit`)
- Status:  Fixed
- Symptom: the drive enabled whenever `dc_volt` was above `min_dc_volt` (20 V): on a bus that the PSU's soft start was
  still charging (or after a mains dip) it loaded the ramp. The PSU's BUS_READY contact was the only guard, and it is
  removed from the PSU.
- Cause:   no start condition on the bus voltage; the 20 V fault limit is for a lost bus, not for starting.
- Fix:     `fault0.start_dc_volt` (default 0 = off, so 24 V stepper drives on small buses are unchanged; set 250 for a
  230 V system) and `fault0.start_time` (0.2 s): DISABLED -> PHASING only with `bus_ok`; `uv_inhibit` shows an enable
  held off. A bus that falls later is still `min_dc_volt`'s fault. `STMBL_FW_VERSION` is now 2 (a new pin configs may
  set; no config change needed, no patch file). Tests: `host/tests/bus/bus_start_inhibit.test` (110 V mains: held
  off, 230 V: starts after 0.2 s; fails without the fix: the pins do not exist) and `bus_start_noinhibit.test`
  (default behaviour unchanged).
