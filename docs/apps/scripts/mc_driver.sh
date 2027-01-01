#!/bin/bash
# Untraced client driver for the memcached wb pilot.
# After one workload the server is shutting down through the SIGINT that the
# ascii "shutdown" command raises; it leaves its event loop only when the main
# loop sees the next event or its ~1 s epoll timeout.  A bare wake connect makes
# that exit deterministic without racing a second workload against it.
port=11311
while true; do
  until ss -ltn 2>/dev/null | grep -q ":$port "; do sleep 0.005; done
  sleep 0.05
  ~/wbapps/mc_client $port > /tmp/mc_client.out 2>&1
  rc=$?
  echo "run=$n client rc=$rc $(tail -1 /tmp/mc_client.out)" >> /tmp/mc_driver.log
  (exec 3<>/dev/tcp/127.0.0.1/$port) 2>/dev/null; exec 3>&- 2>/dev/null
  until ! ss -ltn 2>/dev/null | grep -q ":$port "; do sleep 0.005; done
done
