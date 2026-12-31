#!/bin/bash
cd /home/boxd/detsimA4
bash run2.sh "$1" "$2" "$3" "$4" "$5" 1 2>/dev/null | grep -a "^TRACE"
