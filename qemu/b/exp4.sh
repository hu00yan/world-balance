set -u
cd ~/detsim-b
runqemu() {
  qemu-system-x86_64 -machine pc -accel tcg,thread=single -smp "${SMP:-1}" -m 512 -display none -no-reboot \
    -nodefaults -monitor none -rtc base=2000-01-01T00:00:00 \
    -kernel vmlinuz-virt -initrd initramfs.cpio.gz -cpu qemu64,-rdrand,-rdseed -net none \
    -append "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog" "$@"
}
echo "=== exp4a: -smp 2 icount-only x10"
for i in $(seq 1 10); do
  SMP=2 runqemu -icount shift=10,sleep=off,align=off -serial file:e4_$i.log >/dev/null 2>&1
  echo "smp2 run$i $(grep -E '^H=' e4_$i.log)"
done
echo "=== exp4b: -smp 2 with rr=record (expected rejection)"
rm -f r4.log disk4.qcow2
qemu-img create -f qcow2 disk4.qcow2 64M >/dev/null
SMP=2 runqemu -drive file=disk4.qcow2,if=none,id=img-direct -drive driver=blkreplay,if=none,image=img-direct,id=img-blkreplay -device ide-hd,drive=img-blkreplay \
  -icount shift=10,sleep=off,align=off,rr=record,rrfile=r4.log,rrsnapshot=init -serial file:e4_rr.log 2>&1 | head -3
echo "exp4b exit=$?"
echo "=== exp4c: -smp 1 with accel tcg,thread=multi + rr=record (expected rejection)"
rm -f r4c.log disk4c.qcow2
qemu-img create -f qcow2 disk4c.qcow2 64M >/dev/null
qemu-system-x86_64 -machine pc -accel tcg,thread=multi -smp 1 -m 512 -display none -no-reboot \
  -nodefaults -monitor none -rtc base=2000-01-01T00:00:00 \
  -kernel vmlinuz-virt -initrd initramfs.cpio.gz -cpu qemu64,-rdrand,-rdseed -net none \
  -append "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog" \
  -drive file=disk4c.qcow2,if=none,id=img-direct -drive driver=blkreplay,if=none,image=img-direct,id=img-blkreplay -device ide-hd,drive=img-blkreplay \
  -icount shift=10,sleep=off,align=off,rr=record,rrfile=r4c.log,rrsnapshot=init -serial file:e4c.log 2>&1 | head -3
echo "exp4c exit=$?"
