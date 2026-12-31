#!/bin/bash
cd /home/boxd/detsimA4
bash run1.sh "$1" "$2" "$3" "$4" 1 2>/dev/null | grep -a "^TRACE"
