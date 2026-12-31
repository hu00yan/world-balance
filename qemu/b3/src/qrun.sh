#!/bin/bash
# usage: [APPEND_EXTRA=...] [RTC=base=...] qrun.sh <mode> <logfile> <timeout_s> <qemu args...>
MODE=$1; LOG=$2; TMO=$3; shift 3
cd ~/detsim-b3
rm -f "$LOG"
qemu-system-x86_64 -machine pc -accel tcg,thread=single -smp 1 -m 512 \
  -display none -no-reboot -nodefaults -rtc ${RTC:-base=2000-01-01T00:00:00} \
  -kernel vmlinuz-virt -initrd initrd.cpio.gz -cpu qemu64,-rdrand,-rdseed \
  -append "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off nowatchdog mode=$MODE ${APPEND_EXTRA:-}" \
  "$@" &
QPID=$!
i=0; LIM=$((TMO*10))
while [ $i -lt $LIM ]; do
  if [ -f "$LOG" ] && grep -qa "INIT_DONE" "$LOG" 2>/dev/null; then break; fi
  kill -0 $QPID 2>/dev/null || break
  sleep 0.1; i=$((i+1))
done
sleep 0.3
kill $QPID 2>/dev/null
wait $QPID 2>/dev/null
echo "qrun_done log=$LOG"
