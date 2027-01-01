#!/bin/bash
# sanity.sh — self check of the detsim acceptance harness (run on egress-a after `make`).
# Covers: trace determinism + first-divergence, snapshot branch compare,
#         fault trio (disk errno / net loss+delay / clock jump),
#         speed comparison, lane-A in-process API, fork-follow tracing.
set -u
HERE="$(cd "$(dirname "$0")/.." && pwd)"
cd "$HERE" || exit 1
BIN=./bin
TMP="$(mktemp -d /tmp/detsim-sanity.XXXXXX)"
trap 'rm -rf "$TMP"' EXIT

say() { printf '%s %s\n' "$1" "$2"; }
pass=0; fail=0
ok()  { say PASS "$1"; pass=$((pass+1)); }
bad() { say FAIL "$1"; fail=$((fail+1)); }

echo "== detsim harness sanity ($(uname -srm), $(date -u +%FT%TZ))"
echo "   tmp=$TMP"

# 0. build already done by caller (`make`); check binaries exist
for b in tracesample tracediff snapbranch speedbench target demo_laneA; do
  [ -x "$BIN/$b" ] || { echo "missing $BIN/$b, run make first"; exit 1; }
done

DATA="$TMP/data.bin"; TRACE="$TMP/t.trace"

# 1. same seed twice -> identical trace hash and byte-identical events
$BIN/tracesample --trace "$TMP/a.trace" --seed 1 --quiet -- $BIN/target transact "$DATA" 5 > "$TMP/a.out"
$BIN/tracesample --trace "$TMP/b.trace" --seed 1 --quiet -- $BIN/target transact "$DATA" 5 > "$TMP/b.out"
if $BIN/tracediff "$TMP/a.trace" "$TMP/b.trace" > "$TMP/diff1.out" && cmp -s "$TMP/a.out" "$TMP/b.out"; then
  ok "1. trace: same seed -> identical trace+result ($(head -1 "$TMP/a.out" | tr -d '\n'))"
else
  bad "1. trace: same seed produced different traces"; cat "$TMP/diff1.out"
fi

# 1b. different seed -> first divergence reported
$BIN/tracesample --trace "$TMP/c.trace" --seed 2 --quiet -- $BIN/target transact "$DATA" 5 > "$TMP/c.out"
if $BIN/tracediff "$TMP/a.trace" "$TMP/c.trace" --first > "$TMP/diff2.out"; then
  bad "1b. different seed did not diverge"
else
  if grep -q '^DIVERGE' "$TMP/diff2.out"; then
    ok "1b. tracediff reports first divergence: $(grep -m1 DIVERGE "$TMP/diff2.out")"
  else
    bad "1b. tracediff output missing DIVERGE"; cat "$TMP/diff2.out"
  fi
fi

# 2. snapshot branch compare with a fault branch
if $BIN/snapbranch --at 8 --branch-fault disk-errno:EIO --keep "$TMP/snap" -- $BIN/target transact "$DATA" 3 > "$TMP/snap.out" 2>&1; then
  ok "2. snapbranch: 4/4 checks ($(grep -c '^PASS' "$TMP/snap.out") PASS)"
else
  bad "2. snapbranch failed"; cat "$TMP/snap.out"
fi

# 3a. disk errno injection -> target returns 3 and trace carries FAULT=disk_errno
$BIN/tracesample --trace "$TMP/disk.trace" --disk-errno EIO --quiet -- $BIN/target transact "$DATA" 2 > "$TMP/disk.out"
rc=$?
if [ $rc -eq 3 ] && grep -q 'FAULT=disk_errno' "$TMP/disk.trace"; then
  ok "3a. disk errno: target exit=$rc, $(grep -m1 FAULT= "$TMP/disk.trace" | cut -d'|' -f2- | cut -c1-60)"
else
  bad "3a. disk errno: rc=$rc (want 3), trace FAULT lines: $(grep -c FAULT "$TMP/disk.trace")"
fi

# 3b. net loss 100% -> recv returns EAGAIN, target returns 4
$BIN/tracesample --trace "$TMP/net.trace" --net-loss 100 --quiet -- $BIN/target transact "$DATA" 2 > "$TMP/net.out"
rc=$?
if [ $rc -eq 4 ] && grep -q 'FAULT=net_loss' "$TMP/net.trace"; then
  ok "3b. net loss: target exit=$rc, faults=$(grep -c FAULT=net_loss "$TMP/net.trace")"
else
  bad "3b. net loss: rc=$rc (want 4)"
fi

# 3c. net delay advances the VIRTUAL clock (FLT-3): 2 ops -> 4 socket calls, no wall sleep.
#     Same seed twice must MATCH; each affected socket call records FAULT=net_delay + advance_ns.
$BIN/tracesample --trace "$TMP/delay1.trace" --net-delay 10 --quiet -- $BIN/target transact "$DATA" 2 > "$TMP/delay1.out"
t0=$(date +%s%N)
$BIN/tracesample --trace "$TMP/delay2.trace" --net-delay 200 --quiet -- $BIN/target transact "$DATA" 2 > "$TMP/delay2.out"
t1=$(date +%s%N)
$BIN/tracesample --trace "$TMP/delay3.trace" --net-delay 10 --quiet -- $BIN/target transact "$DATA" 2 > "$TMP/delay3.out"
nd=$(grep -c 'FAULT=net_delay' "$TMP/delay1.trace")
adv=$(grep -c 'FAULT=net_delay advance_ns=10000000' "$TMP/delay1.trace")
ms=$(( (t1 - t0) / 1000000 ))
if [ "$nd" -ge 4 ] && [ "$adv" -ge 4 ] && [ "$ms" -lt 600 ] && \
   $BIN/tracediff "$TMP/delay1.trace" "$TMP/delay3.trace" > "$TMP/delay.diff"; then
  ok "3c. net delay: $nd socket calls advanced the virtual clock 10ms each (no wall sleep; 200ms/call run took ${ms}ms), same seed MATCH"
else
  bad "3c. net delay: FAULT=net_delay x$nd advance10ms x$adv wall=${ms}ms (want >=4 >=4 <600, MATCH)"
  cat "$TMP/delay.diff" 2>/dev/null || true
fi

# 3d. clock jump 5000 ms at start
$BIN/tracesample --trace "$TMP/clk.trace" --clock-jump 5000@1 --quiet -- $BIN/target transact "$DATA" 2 > "$TMP/clk.out"
if grep -q 'ts=1700000005' "$TMP/clk.trace"; then
  ok "3d. clock jump: $(grep -m1 clock_gettime "$TMP/clk.trace")"
else
  bad "3d. clock jump not observed: $(grep -m1 clock_gettime "$TMP/clk.trace")"
fi

# 4. speed comparing same workload native vs simulated
if $BIN/speedbench --ops 1000 --target $BIN/target --work "$TMP" --json > "$TMP/speed.json" && grep -q '"ops":1000' "$TMP/speed.json"; then
  ok "4. speedbench: $(cat "$TMP/speed.json")"
else
  bad "4. speedbench failed"; cat "$TMP/speed.json" 2>/dev/null
fi

# 5. lane A in-process trace API + tracediff
$BIN/demo_laneA "$TMP/laneA1.trace" 7 > /dev/null
$BIN/demo_laneA "$TMP/laneA2.trace" 7 > /dev/null
$BIN/demo_laneA "$TMP/laneA3.trace" 8 > /dev/null
if $BIN/tracediff "$TMP/laneA1.trace" "$TMP/laneA2.trace" > /dev/null && \
   ! $BIN/tracediff "$TMP/laneA1.trace" "$TMP/laneA3.trace" --first > "$TMP/laneAdiff.out"; then
  ok "5. laneA API: same seed matches, other seed diverges ($(grep -m1 DIVERGE "$TMP/laneAdiff.out" | cut -c1-60))"
else
  bad "5. laneA API check failed"
fi

# 5b. fast path (seccomp user-notif): deterministic + same result as ptrace and as native-seeded
$BIN/fasttrace --trace "$TMP/fastA.trace" --seed 1 --quiet -- $BIN/target transact "$DATA" 5 > "$TMP/fastA.out"
$BIN/fasttrace --trace "$TMP/fastB.trace" --seed 1 --quiet -- $BIN/target transact "$DATA" 5 > "$TMP/fastB.out"
if $BIN/tracediff "$TMP/fastA.trace" "$TMP/fastB.trace" > /dev/null && cmp -s "$TMP/fastA.out" "$TMP/a.out"; then
  ok "5b. fasttrace (seccomp): deterministic and matches ptrace result ($(head -1 "$TMP/fastA.out" | tr -d '\n'))"
else
  bad "5b. fasttrace determinism/result mismatch"; diff "$TMP/fastA.out" "$TMP/a.out" | head -4
fi

# 6. fork-follow tracing: children show up as separate pids (interleaving is not
#    deterministic, so this checks coverage, not hash equality)
$BIN/tracesample --trace "$TMP/follow.trace" --follow --quiet -- /bin/sh -c "/bin/echo one; /bin/echo two" > /dev/null 2>&1
pids=$(awk -F'|' '!/^#/ {print $2}' "$TMP/follow.trace" | sort -u | wc -l | tr -d ' ')
if [ "$pids" -ge 2 ]; then
  ok "6. fork-follow: traced $pids pids, $(grep -c '|' "$TMP/follow.trace") events"
else
  bad "6. fork-follow: expected >=2 pids, got $pids"
fi

# 7. unified seed file (detsim-seed v1): C tracer hash == Python twin hash,
#    same seed file reproduces the trace, and the file is equivalent to the legacy flags
PYH=$(python3 src/detsim_seed.py hash tests/seeds/fault.seed)
$BIN/tracesample --trace "$TMP/s1.trace" --seedfile tests/seeds/fault.seed --quiet -- $BIN/target transact "$DATA" 5 > "$TMP/s1.out"
$BIN/tracesample --trace "$TMP/s2.trace" --seedfile tests/seeds/fault.seed --quiet -- $BIN/target transact "$DATA" 5 > "$TMP/s2.out"
CH=$(head -1 "$TMP/s1.trace" | sed -n 's/.*plan=\([0-9a-f]\{16\}\).*/\1/p')
$BIN/tracesample --trace "$TMP/s3.trace" --seed 1 --disk-errno EIO@10,15 --clock-jump 5000@1 --quiet -- $BIN/target transact "$DATA" 5 > "$TMP/s3.out"
if [ "$PYH" = "$CH" ] && $BIN/tracediff "$TMP/s1.trace" "$TMP/s2.trace" > /dev/null && \
   $BIN/tracediff "$TMP/s1.trace" "$TMP/s3.trace" > /dev/null; then
  ok "7. seed file: hash C==Python ($CH), same seed file -> MATCH, == legacy flags"
else
  bad "7. seed file check failed: py=$PYH c=$CH"
fi

# 7b. seed diff / mutate CLI
python3 src/detsim_seed.py mutate tests/seeds/fault.seed --rng 3 --out "$TMP/mut.seed" > /dev/null
if python3 src/detsim_seed.py diff tests/seeds/fault.seed "$TMP/mut.seed" | grep -q '^[-+]' ; then
  ok "7b. seed mutate+diff: $(python3 src/detsim_seed.py diff tests/seeds/fault.seed "$TMP/mut.seed" | head -1)"
else
  bad "7b. seed mutate produced no diff"
fi

# 7c. lane A consumes the same seed notation (effect table) and records plan hash
$BIN/demo_laneA "$TMP/la_seed.trace" 7 10 tests/seeds/lanea.seed > /dev/null
PL=$(head -1 "$TMP/la_seed.trace" | sed -n 's/.*plan=\([0-9a-f]\{16\}\).*/\1/p')
PYL=$(python3 src/detsim_seed.py hash tests/seeds/lanea.seed)
if [ -n "$PL" ] && [ "$PL" = "$PYL" ] && grep -q '^# seed-event sched.pick' "$TMP/la_seed.trace"; then
  ok "7c. laneA seed table: plan=$PL matches Python hash, sched.pick consumed ($(grep -c '^# seed-event' "$TMP/la_seed.trace") events)"
else
  bad "7c. laneA seed table failed: plan=$PL py=$PYL"
fi

# 8. serial deterministic scheduler: sched.pick events pick tracee interleaving
if [ -x "$BIN/sched2" ]; then
  for i in 1 2 3; do
    timeout 20 $BIN/tracesample --trace "$TMP/sc$i.trace" --seedfile tests/seeds/sched_interleave.seed --quiet -- $BIN/sched2 > "$TMP/sc$i.out"
  done
  timeout 20 $BIN/tracesample --trace "$TMP/sc_rr.trace" --sched --quiet -- $BIN/sched2 > "$TMP/sc_rr.out"
  if $BIN/tracediff "$TMP/sc1.trace" "$TMP/sc2.trace" > /dev/null && \
     $BIN/tracediff "$TMP/sc2.trace" "$TMP/sc3.trace" > /dev/null && \
     grep -q 'LOG ABABABABABAB' "$TMP/sc1.out" && grep -q 'LOG AAAAAABBBBBB' "$TMP/sc_rr.out"; then
    ok "8. sched.pick plan: 3/3 identical traces, interleaving $(cat "$TMP/sc1.out" | tr -d '\n') vs RR $(cat "$TMP/sc_rr.out" | tr -d '\n')"
  else
    bad "8. serial scheduler: $(cat "$TMP/sc1.out" 2>/dev/null | tr -d '\n') / rr $(cat "$TMP/sc_rr.out" 2>/dev/null | tr -d '\n')"
  fi
else
  bad "8. sched2 binary missing"
fi

# 9. strict seed parsing: an unknown token or unknown event op is refused everywhere.
#    A silently dropped token would turn "50 % of calls fail" into "every call fails".
printf '# detsim-seed v1 seed=1\ndisk.errno at=10 errno=5 ops=15 count=0 pct=50 frobnicate=1\n' > "$TMP/strict_tok.seed"
printf '# detsim-seed v1 seed=1\nproc.teleport at=25 actor=0\n' > "$TMP/strict_op.seed"
printf '# detsim-seed v1 seed=1\nproc.kill at=25 actor=0 count=1 signal=NOSUCHSIG\n' > "$TMP/strict_op2.seed"
py_tok=0; py_op=0; py_op2=0
python3 src/detsim_seed.py hash "$TMP/strict_tok.seed" > /dev/null 2>&1 || py_tok=1
python3 src/detsim_seed.py hash "$TMP/strict_op.seed" > /dev/null 2>&1 || py_op=1
python3 src/detsim_seed.py hash "$TMP/strict_op2.seed" > /dev/null 2>&1 || py_op2=1
timeout 20 $BIN/tracesample --trace "$TMP/st1.trace" --seedfile "$TMP/strict_tok.seed" --quiet -- $BIN/target transact "$TMP/st.bin" 2 > "$TMP/st1.out" 2>&1; rc_tok=$?
timeout 20 $BIN/tracesample --trace "$TMP/st2.trace" --seedfile "$TMP/strict_op.seed" --quiet -- $BIN/target transact "$TMP/st.bin" 2 > "$TMP/st2.out" 2>&1; rc_op=$?
timeout 20 $BIN/demo_laneA "$TMP/st3.trace" 7 10 "$TMP/strict_tok.seed" > "$TMP/st3.out" 2>&1; rc_la=$?
if [ "$py_tok" = 1 ] && [ "$py_op" = 1 ] && [ "$py_op2" = 1 ] && [ "$rc_tok" != 0 ] && [ "$rc_op" != 0 ] && [ "$rc_la" != 0 ]; then
  ok "9. strict seed: unknown token and unknown event op rejected (python twin, ptrace tracer, lane A)"
else
  bad "9. strict seed: not rejected everywhere (py=$py_tok/$py_op/$py_op2 tracer=$rc_tok/$rc_op laneA=$rc_la)"
fi

# 9b. wb CLI (`wb seed`): same seed hash as the Python twin, and the Chaos Mesh compiler
WB="$HERE/../wb"
if [ -x "$WB" ]; then
  wb_tok=0; wb_op=0
  "$WB" seed hash "$TMP/strict_tok.seed" > /dev/null 2>&1 || wb_tok=1
  "$WB" seed hash "$TMP/strict_op.seed" > /dev/null 2>&1 || wb_op=1
  "$WB" seed from-chaosmesh ../seed/examples/chaosmesh/time-chaos.yaml -o "$TMP/cm.seed" > /dev/null 2>&1
  cm_wb=$("$WB" seed hash "$TMP/cm.seed" 2>/dev/null)
  cm_py=$(python3 src/detsim_seed.py hash "$TMP/cm.seed" 2>/dev/null)
  "$WB" seed from-chaosmesh ../seed/examples/chaosmesh/io-fault-50.yaml -o "$TMP/cm50.seed" > /dev/null 2>&1
  cm50_hash=$("$WB" seed hash "$TMP/cm50.seed" 2>/dev/null)
  cm50_py=$(python3 src/detsim_seed.py hash "$TMP/cm50.seed" 2>/dev/null)
  if [ "$wb_tok" = 1 ] && [ "$wb_op" = 1 ] && [ -n "$cm_wb" ] && [ "$cm_wb" = "$cm_py" ] && \
     grep -q 'pct=50' "$TMP/cm50.seed" && [ "$cm50_hash" = "$cm50_py" ]; then
    ok "9b. wb seed: strict parse ($wb_tok/$wb_op), from-chaosmesh wb==python ($cm_wb), percent 50 -> pct=50 ($cm50_hash)"
  else
    bad "9b. wb seed: strict=$wb_tok/$wb_op cm=$cm_wb/$cm_py cm50=$cm50_hash/$cm50_py"
  fi
else
  echo "skip 9b: $WB not built"
fi

# 10. detsim-seed v1.1: the same v1.1 seed hashes identically in the C++ wb, the Python twin
#     and the C tracer (plan= line), and the v1 seeds above still hash the same
V11="../seed/examples/v11.seed"
$BIN/tracesample --trace "$TMP/v11.trace" --seedfile "$V11" --quiet -- $BIN/target transact "$TMP/v11.bin" 5 > /dev/null 2>&1
v11_c=$(head -1 "$TMP/v11.trace" | sed -n 's/.*plan=\([0-9a-f]\{16\}\).*/\1/p')
v11_py=$(python3 src/detsim_seed.py hash "$V11")
v11_wb=""
[ -x "$WB" ] && v11_wb=$("$WB" seed hash "$V11" 2>/dev/null)
if [ "$v11_c" = "$v11_py" ] && { [ -z "$v11_wb" ] || [ "$v11_wb" = "$v11_py" ]; }; then
  ok "10. seed v1.1 hash: C tracer == Python == wb ($v11_py)"
else
  bad "10. seed v1.1 hash mismatch: c=$v11_c py=$v11_py wb=$v11_wb"
fi

# 11. pct= deterministic draw: hash(seed,seq)%100 < pct — the knob must actually decide
printf '# detsim-seed v1 seed=1\ndisk.errno at=1 errno=5 ops=15 count=0 pct=1\n' > "$TMP/p1.seed"
printf '# detsim-seed v1 seed=1\ndisk.errno at=1 errno=5 ops=15 count=0 pct=99\n' > "$TMP/p99.seed"
$BIN/tracesample --trace "$TMP/p1.trace" --seedfile "$TMP/p1.seed" --quiet -- $BIN/target transact "$TMP/p1.bin" 5 > /dev/null 2>&1
$BIN/tracesample --trace "$TMP/p99a.trace" --seedfile "$TMP/p99.seed" --quiet -- $BIN/target transact "$TMP/p99.bin" 5 > /dev/null 2>&1
$BIN/tracesample --trace "$TMP/p99b.trace" --seedfile "$TMP/p99.seed" --quiet -- $BIN/target transact "$TMP/p99.bin" 5 > /dev/null 2>&1
if [ "$(grep -c FAULT=disk_errno "$TMP/p1.trace")" = 0 ] && [ "$(grep -c FAULT=disk_errno "$TMP/p99a.trace")" -ge 1 ] && \
   $BIN/tracediff "$TMP/p99a.trace" "$TMP/p99b.trace" > /dev/null; then
  ok "11. pct draw: pct=1 no fault, pct=99 fires, same seed -> same trace"
else
  bad "11. pct draw failed: p1=$(grep -c FAULT=disk_errno "$TMP/p1.trace") p99=$(grep -c FAULT=disk_errno "$TMP/p99a.trace")"
fi

# 12. path= filter: only the matching path is faulted (fd -> path resolved from openat)
printf '# detsim-seed v1 seed=1\ndisk.errno at=1 errno=5 ops=15 count=0 path=*nomatch*.bin\n' > "$TMP/pathA.seed"
printf '# detsim-seed v1 seed=1\ndisk.errno at=1 errno=5 ops=15 count=0 path=*match*.bin\n' > "$TMP/pathB.seed"
$BIN/tracesample --trace "$TMP/pathA.trace" --seedfile "$TMP/pathA.seed" --quiet -- $BIN/target transact "$TMP/pathA.bin" 5 > /dev/null 2>&1
$BIN/tracesample --trace "$TMP/pathB.trace" --seedfile "$TMP/pathB.seed" --quiet -- $BIN/target transact "$TMP/path_match.bin" 5 > /dev/null 2>&1
if [ "$(grep -c FAULT=disk_errno "$TMP/pathA.trace")" = 0 ] && [ "$(grep -c FAULT=disk_errno "$TMP/pathB.trace")" -ge 1 ]; then
  ok "12. path filter: non-matching pattern fires nothing, matching path fires"
else
  bad "12. path filter failed: A=$(grep -c FAULT=disk_errno "$TMP/pathA.trace") B=$(grep -c FAULT=disk_errno "$TMP/pathB.trace")"
fi

# 13. until= window: active only for at <= seq < until (the first openat is seq 3)
printf '# detsim-seed v1 seed=1\ndisk.errno at=1 errno=5 ops=15 count=0 until=3\n' > "$TMP/w3.seed"
printf '# detsim-seed v1 seed=1\ndisk.errno at=1 errno=5 ops=15 count=0 until=4\n' > "$TMP/w4.seed"
$BIN/tracesample --trace "$TMP/w3.trace" --seedfile "$TMP/w3.seed" --quiet -- $BIN/target transact "$TMP/w3.bin" 5 > /dev/null 2>&1
$BIN/tracesample --trace "$TMP/w4.trace" --seedfile "$TMP/w4.seed" --quiet -- $BIN/target transact "$TMP/w4.bin" 5 > /dev/null 2>&1
if [ "$(grep -c FAULT=disk_errno "$TMP/w3.trace")" = 0 ] && [ "$(grep -c FAULT=disk_errno "$TMP/w4.trace")" -ge 1 ]; then
  ok "13. until window: closed at seq 3 (no fault), open at seq 4 (fault)"
else
  bad "13. until window failed: w3=$(grep -c FAULT=disk_errno "$TMP/w3.trace") w4=$(grep -c FAULT=disk_errno "$TMP/w4.trace")"
fi

# 14. proc.kill: the root tracee dies at its sequence point (exit 128+SIGKILL) and the trace says so
printf '# detsim-seed v1 seed=1\nproc.kill at=6 actor=0 count=1 signal=SIGKILL\n' > "$TMP/kill.seed"
$BIN/tracesample --trace "$TMP/kill.trace" --seedfile "$TMP/kill.seed" --quiet -- $BIN/target transact "$TMP/kill.bin" 5 > /dev/null 2>&1; rc_kill=$?
if [ "$rc_kill" = 137 ] && grep -q 'seed-event proc.kill at=6 actor=0 count=1 signal=9 seq=6' "$TMP/kill.trace"; then
  ok "14. proc.kill: tracee killed at seq 6 (exit 137), seed-event recorded"
else
  bad "14. proc.kill failed: rc=$rc_kill"
fi

# 15. proc.pause: no progress inside [at, until) — the sequence skips the window and resumes at until
printf '# detsim-seed v1 seed=1\nproc.pause at=6 actor=0 until=12\n' > "$TMP/pause.seed"
$BIN/tracesample --trace "$TMP/pause.trace" --seedfile "$TMP/pause.seed" --quiet -- $BIN/target transact "$TMP/pause.bin" 5 > /dev/null 2>&1; rc_pause=$?
if [ "$rc_pause" = 0 ] && grep -q 'seed-event proc.pause at=6 actor=0 until=12 seq=6' "$TMP/pause.trace" && \
   ! grep -Eq '^(6|7|8|9|10|11)\|' "$TMP/pause.trace" && grep -q '^12|' "$TMP/pause.trace"; then
  ok "15. proc.pause: seq 6..11 skipped, resumes at 12"
else
  bad "15. proc.pause failed: rc=$rc_pause"
fi

# 16. wb seed new carries the v1.1 fields and the result hashes like the Python twin
if [ -x "$WB" ]; then
  "$WB" seed new --seed 7 --disk-errno EIO@10,15,count=1,pct=50,path=/x --clock-jump 5000@1,until=9 \
      --proc-kill 25,signal=SIGTERM --proc-pause 3,until=9 --out "$TMP/new11.seed" > /dev/null 2>&1
  h_wb=$("$WB" seed hash "$TMP/new11.seed" 2>/dev/null)
  h_py=$(python3 src/detsim_seed.py hash "$TMP/new11.seed" 2>/dev/null)
  if [ -n "$h_wb" ] && [ "$h_wb" = "$h_py" ] && grep -q 'proc.kill at=25' "$TMP/new11.seed" && \
     grep -q 'pct=50' "$TMP/new11.seed" && grep -q 'until=9' "$TMP/new11.seed"; then
    ok "16. wb seed new v1.1 flags (pct/path/until/proc.kill/proc.pause), hash wb==python ($h_wb)"
  else
    bad "16. wb seed new v1.1: wb=$h_wb py=$h_py"
  fi
  "$WB" seed from-chaosmesh ../seed/examples/chaosmesh/pod-failure.yaml -o "$TMP/pf.seed" > /dev/null 2>&1
  if grep -q 'proc.pause at=6 actor=0 until=12' "$TMP/pf.seed" 2>/dev/null; then
    ok "16b. from-chaosmesh PodChaos pod-failure -> proc.pause window"
  else
    bad "16b. from-chaosmesh pod-failure did not compile to proc.pause"
  fi
fi

echo "== summary: $pass passed, $fail failed"
[ $fail -eq 0 ] || exit 1
