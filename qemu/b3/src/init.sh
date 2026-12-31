#!/busybox sh
/bin/busybox --install -s /bin
export PATH=/bin:/sbin:/usr/bin:/usr/sbin
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t devtmpfs devtmpfs /dev 2>/dev/null
K=/lib/modules/6.6.142-0-virt
for m in crc64 crc64-rocksoft t10-pi sd_mod evdev failover net_failover virtio_net virtio_blk e1000; do
  insmod $K/$m.ko 2>/dev/null
done
MODE=$(tr ' ' '\n' < /proc/cmdline | sed -n 's/^mode=//p')
echo "INIT mode=$MODE"
case "$MODE" in
  info)
    echo "== net"; ls /sys/class/net 2>/dev/null
    echo "== input"; ls /dev/input 2>/dev/null
    echo "== block"; ls /dev/sd* /dev/vd* 2>/dev/null
    echo "== clocksource"; cat /sys/devices/system/clocksource/clocksource0/current_clocksource 2>/dev/null
    echo "== usable"; cat /sys/devices/system/clocksource/clocksource0/available_clocksource 2>/dev/null
    ;;
  timers)
    /probe/probe
    ;;
  block)
    i=0
    while [ ! -e /sys/block/sda ] && [ ! -e /sys/block/vda ] && [ $i -lt 300 ]; do sleep 1; i=$((i+1)); done
    D=/dev/vda; [ -e /sys/block/sda ] && D=/dev/sda
    echo "dev=$D wait_i=$i sysblock=$(ls /sys/block | tr '\n' ',') devs=$(ls /dev/sd* /dev/vd* 2>/dev/null | tr '\n' ',')"
    dd if=/dev/zero of=$D bs=4096 count=16 2>/dev/null
    printf 'B3-BLOCK-PATTERN-0123456789abcdef' | dd of=$D bs=4096 seek=3 conv=notrunc 2>/dev/null
    sync
    for k in 0 1 2 3 7 15 3; do
      dd if=$D bs=4096 skip=$k count=1 2>/dev/null | sha256sum | cut -c1-16
    done
    echo "BLOCK_END"
    ;;
  serial)
    if stty -F /dev/ttyS0 raw -echo 2>/dev/null; then echo "stty_ok"; else echo "stty_fail"; fi
    sleep 1
    timeout 15 dd if=/dev/ttyS0 of=/tmp/s.in bs=1 count=20 2>/dev/null
    echo "nbytes=$(wc -c < /tmp/s.in)"
    echo "serial_in=$(sha256sum /tmp/s.in | cut -c1-32)"
    echo "SERIAL_END"
    ;;
  net)
    i=0
    while [ ! -e /sys/class/net/eth0 ] && [ $i -lt 50 ]; do usleep 100000; i=$((i+1)); done
    echo "ifaces=$(ls /sys/class/net | tr '\n' ' ')"
    ip link set eth0 up
    ip addr add 10.0.2.15/24 dev eth0
    ip route add default via 10.0.2.2
    ping -c 3 -W 10 10.0.2.2 > /tmp/ping.raw 2>&1
    grep -E 'seq=' /tmp/ping.raw | sed 's/ time=.*//' > /tmp/ping.out
    echo "ping=$(sha256sum /tmp/ping.out | cut -c1-32)"
    sed -n '1,6p' /tmp/ping.raw
    cat /tmp/ping.out
    echo "NET_END"
    ;;
  kbd)
    i=0
    while [ ! -e /dev/input/event0 ] && [ $i -lt 50 ]; do usleep 100000; i=$((i+1)); done
    echo "event0=$(ls /dev/input/event0 2>/dev/null)"
    if [ -e /dev/input/event0 ]; then
      echo KBD_READY
      dd if=/dev/input/event0 bs=24 count=16 of=/tmp/k.bin 2>/dev/null
      ls -la /tmp/k.bin
      echo "kbd=$(sha256sum /tmp/k.bin | cut -c1-32)"
    fi
    echo "KBD_END"
    ;;
esac
echo "INIT_DONE"
poweroff -f
