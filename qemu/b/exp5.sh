set -u
cd ~/detsim-b
now() { date +%s.%N; }
el() { echo "$2 - $1" | bc; }

runqemu() {
  qemu-system-x86_64 -machine pc -accel tcg,thread=single -smp 1 -m 512 -display none -no-reboot \
    -nodefaults -monitor none -rtc base=2000-01-01T00:00:00 \
    -kernel vmlinuz-virt -initrd initramfs.cpio.gz -cpu qemu64,-rdrand,-rdseed -net none \
    -append "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog" "$@"
}

echo "=== native (probe binary directly on host)"
for i in 1 2 3; do
  s=$(now); ./init > native_$i.log 2>/dev/null; e=$(now)
  echo "native run$i wall=$(el $s $e)s $(grep -E '^elapsed=|^H=' native_$i.log | tr '\n' ' ')"
done

echo "=== TCG without icount (3 runs)"
for i in 1 2 3; do
  s=$(now); runqemu -serial file:e5_tcg_$i.log >/dev/null 2>&1; e=$(now)
  echo "tcg-noicount run$i wall=$(el $s $e)s $(grep -E '^elapsed=|^H=' e5_tcg_$i.log | tr '\n' ' ')"
done

echo "=== TCG with icount shift=10 (1 run), shift=5, shift=3, shift=0"
for sh in 10 5 3 0; do
  s=$(now); runqemu -icount shift=$sh,sleep=off,align=off -serial file:e5_ic$sh.log >/dev/null 2>&1; e=$(now)
  echo "tcg-icount shift=$sh wall=$(el $s $e)s $(grep -E '^elapsed=|^H=' e5_ic$sh.log | tr '\n' ' ')"
done

echo "=== KVM (if usable)"
s=$(now)
sudo -n qemu-system-x86_64 -machine pc -accel kvm -cpu host -smp 1 -m 512 -display none -no-reboot \
  -nodefaults -monitor none -rtc base=2000-01-01T00:00:00 \
  -kernel vmlinuz-virt -initrd initramfs.cpio.gz -net none \
  -append "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog" \
  -serial file:e5_kvm.log > kvm_out.txt 2>&1
e=$(now)
echo "kvm exit=$? wall=$(el $s $e)s $(grep -E '^elapsed=|^H=' e5_kvm.log 2>/dev/null | tr '\n' ' ')"
head -3 kvm_out.txt

echo "=== cpu flags (ibs/retired perf)"
lscpu | grep -o -E 'ibs[a-z_]*|perfctr[a-z0-9_]*|perfmon_v2|svm|vmx' | sort -u | tr '\n' ' '; echo
