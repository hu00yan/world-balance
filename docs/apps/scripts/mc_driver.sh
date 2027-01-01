#!/bin/bash
port=11311
n=0
while true; do
  until ss -ltn 2>/dev/null | grep -q ":$port "; do sleep 0.01; done
  n=$((n+1))
  sleep 0.05
  python3 ~/wbapps/mc_client.py $port > /tmp/mc_client.out 2>&1
  rc=$?
  echo "run=$n client rc=$rc $(tail -1 /tmp/mc_client.out)" >> /tmp/mc_driver.log
  sleep 0.05
done
