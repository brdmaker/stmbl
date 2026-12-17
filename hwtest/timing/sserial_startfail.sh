#!/bin/bash
# A smart-serial start that fails, and a probe that loses a request: the
# drive's sserial0.test_drop drops the first bytes of the next request on an
# idle link (as the race fixed 2026-12-07 did). DEBUGNOTES 2026-12-03 "pos_fb
# reads 0.000 for a whole run" and 2026-12-08:
#  1. N port restarts under halrun, each with a dropped request: no running
#     period may read pos_fb 0.000 (hm2 went on to state 3 after a failed start
#     and read zeros, no error, no fault count; the brdmaker/linuxcnc 2.9.10 hm2
#     restarts the port instead), fault-count stays 0.
#  2. M probes (hm2 loads) with a dropped request, each followed by a clean
#     one: the clean one must find the drive (the drive kept garbage and its
#     link "alive" for good, every probe after failed until a power cycle).
#  3. the probe with the dropped request must find the drive too (hm2 gave up
#     on one lost reply: brdmot issue #1; the 2.9.10 hm2 retries).
#   hwtest/timing/sserial_startfail.sh [N [M]]    (20 10)
# Nothing is enabled, no motor moves. LinuxCNC and halrun must not run.
set -u
N=${1:-20}; M=${2:-10}; P=hm2_7c81.0
HERE=$(cd "$(dirname "$0")" && pwd); T=$(mktemp -d /tmp/sserial-startfail.XXXX)
CLI=$HERE/../../servoterm-cli/servoterm-cli
setd() { $CLI -c "sserial0.test_drop = $1" >/dev/null 2>&1; }
fail=0
setd 0
cat > $T/run.hal <<H
loadrt hostmot2
loadrt hm2_spix config=" sserial_port_0=00000000" spiclk_rate=25000 spiclk_rate_rd=25000
loadrt threads name1=servo period1=1000000
addf $P.read servo
addf $P.write servo
loadrt sampler cfg=ffuu depth=200000
addf sampler.0 servo
net s0 $P.stbl.0.0.pos_fb sampler.0.pin.0
net s1 $P.stbl.0.0.vel_fb sampler.0.pin.1
net s2 $P.sserial.port-0.port_state sampler.0.pin.2
net s3 $P.sserial.port-0.fault-count sampler.0.pin.3
start
loadusr -w sleep $((N * 6 + 60))  # outlives the restarts (halcmd is slow on the Pi): +15 cut the last ones off
H
halrun -f $T/run.hal > $T/run.log 2>&1 & HR=$!
for i in $(seq 60); do halcmd getp $P.stbl.0.0.pos_fb >/dev/null 2>&1 && break; sleep 0.5; done; sleep 1
timeout $((N * 6 + 30)) halsampler -t > $T/samples.txt 2>/dev/null & SP=$!
for k in $(seq $N); do
  halcmd setp $P.sserial.port-0.run 0; sleep 0.8; setd 1; sleep 0.2
  halcmd setp $P.sserial.port-0.run 1; sleep 2.5
done
setd 0
kill $SP 2>/dev/null; wait $SP 2>/dev/null
for p in $(pgrep -P $HR) $HR; do for c in $(pgrep -P $p); do kill $c 2>/dev/null; done; kill $p 2>/dev/null; done
wait $HR 2>/dev/null; halrun -U >/dev/null 2>&1
python3 - $T/samples.txt <<'PY' || fail=1
import sys
rows = [l.split() for l in open(sys.argv[1]) if l.strip()]
prev, runs, bad, i = None, 0, 0, 0
while i < len(rows):
    if int(rows[i][3]) == 3 and prev == 2:
        j = i
        while j < len(rows) and int(rows[j][3]) == 3:
            j += 1
        seg = rows[i:j]
        zeros = sum(1 for r in seg[2:] if abs(float(r[1])) < 1e-9)
        runs += 1
        if zeros > len(seg) // 2 or seg[-1][4] != seg[0][4]:
            bad += 1
            print("  a run of %d cycles: pos_fb 0.000 in %d, fault-count %s -> %s" % (len(seg), zeros, seg[0][4], seg[-1][4]))
        prev = 3; i = j; continue
    prev = int(rows[i][3]); i += 1
print("restarts: %d runs, %d bad" % (runs, bad))
sys.exit(1 if bad or runs < 2 else 0)
PY
echo "  hm2: $(grep -c "starting again" $T/run.log) start(s) retried, $(grep -c "after 3 tries" $T/run.log) gave up"
printf 'loadrt hostmot2\nloadrt hm2_spix config=" sserial_port_0=00000000" spiclk_rate=25000 spiclk_rate_rd=25000\n' > $T/probe.hal
ok=0; dok=0
for k in $(seq $M); do
  setd 1; sleep 1; timeout 60 halrun -f $T/probe.hal > $T/probe-drop-$k.log 2>&1; halrun -U >/dev/null 2>&1; setd 0; sleep 1
  grep -q "Board $P.stbl" $T/probe-drop-$k.log && dok=$((dok + 1))
  timeout 60 halrun -f $T/probe.hal > $T/probe-$k.log 2>&1; halrun -U >/dev/null 2>&1
  grep -q "Board $P.stbl" $T/probe-$k.log && ok=$((ok + 1))
  sleep 1
done
# 3. the probe with the dropped request itself: hm2 read the remote's config
# once and gave up ("Timeout trying to read config data"), and a lost
# discovery reply looked like an empty channel (brdmot issue #1; 4 of 10
# found before; the brdmaker/linuxcnc 2.9.10 hm2 retries both)
echo "probes with a dropped request: found the drive $dok of $M (`grep -l 'read of addr' $T/probe-drop-*.log 2>/dev/null | wc -l` with a config read retried)"
echo "probes after a dropped request: the clean one found the drive $ok of $M"
[ $ok = $M ] && [ $dok = $M ] || fail=1
echo "logs: $T"
exit $fail
