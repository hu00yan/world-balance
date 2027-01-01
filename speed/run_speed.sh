#!/bin/bash
# run_speed.sh <kernel> <initrd> <mask> <scx> <rng> <label> [reps]
K="$1"; I="$2"; M="$3"; X="$4"; R="$5"; L="$6"; N="${7:-3}"
EXTRA_APPEND="${EXTRA_APPEND:-mitigations=off pti=off nokaslr random.trust_cpu=off clocksource=tsc nowatchdog}"
RNG=""; if [ "$R" = "1" ]; then RNG="detsim_rng.seed=1"; fi
durs=""
for r in $(seq 1 "$N"); do
  QEMU_AUDIO_DRV=none timeout 120 qemu-system-x86_64 -m 1024 -smp 1 \
    -kernel "$K" -initrd "$I" \
    -append "console=ttyS0 rdinit=/init panic=-1 quiet $EXTRA_APPEND ds.seed=1 ds.mask=$M ds.scx=$X ds.ops=500000 $RNG" \
    -nographic -no-reboot -enable-kvm -cpu host > /tmp/q.$$ 2>&1
  line=$(grep -a 'GUEST_T0=' /tmp/q.$$ | tail -1 | tr -d '\r')
  t0=$(echo "$line" | sed 's/.*GUEST_T0=\([0-9.]*\).*/\1/')
  t1=$(echo "$line" | sed 's/.*GUEST_T1=\([0-9.]*\).*/\1/')
  ck=$(grep -a 'RESULT' /tmp/q.$$ | tail -1 | tr -d '\r' | sed 's/.*checksum=//')
  d=$(python3 -c "print('%.3f' % (float('$t1')-float('$t0')))")
  echo "$L rep$r ${d}s ck=$ck"
  durs="$durs $d"
done
python3 -c "
import sys
v=[float(x) for x in '$durs'.split()]
print('ARM %-30s n=%d mean=%.3fs min=%.3f max=%.3f' % ('$L', len(v), sum(v)/len(v), min(v), max(v)))
"
