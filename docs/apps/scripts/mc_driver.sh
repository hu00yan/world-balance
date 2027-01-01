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
  python3 ~/wbapps/mc_client.py $port > /tmp/mc_client.out 2>&1
  python3 -c "import socket
try:
    s = socket.create_connection(('127.0.0.1', $port), 0.2); s.close()
except Exception: pass"
  until ! ss -ltn 2>/dev/null | grep -q ":$port "; do sleep 0.005; done
done
