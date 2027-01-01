#!/bin/bash
# usage: one3.sh <kernel> <seed> <mask> <scx> <rng> <wl>
cd /home/boxd/detsimA4
bash run3.sh "$1" "$2" "$3" "$4" "$5" "$6" 1 2>/dev/null | grep -a -E "^(TRACE|TTL)"
