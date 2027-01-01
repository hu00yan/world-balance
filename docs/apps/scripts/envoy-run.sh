#!/bin/sh
cd /
mkdir -p /dev/shm /tmp
mount -t tmpfs tmpfs /dev/shm 2>/dev/null
chmod 1777 /dev/shm /tmp
ifconfig lo 127.0.0.1 up 2>/dev/null || ip link set lo up 2>/dev/null
/upstream &
./envoy -c /envoy.yaml -l error --base-id 0 &
i=0
while ! grep -q ':7148' /proc/net/tcp; do i=$((i+1)); [ $i -gt 5000 ] && break; done
echo "WAIT_LOOP i=$i lines=$(wc -l < /proc/net/tcp)"
grep ':7148' /proc/net/tcp
echo "GUEST_DATE=$(date +%s)"
./client 8 29001
RC=$?
echo "CLIENT_RC=$RC"
exit $RC
