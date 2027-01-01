#!/bin/bash
# Runs the N=2 core matrix plus scaling arms and prints a compact table.
set -euo pipefail
cd "$(dirname "$0")/.."

run_sim() { # seed nodes end_ms tag
  ./bin/multid sim --nodes "$2" --seed "$1" --end-ms "$3" --out "out/$4" > "out/$4.log"
  printf "sim seed=%s N=%s end=%sms  %s\n" "$1" "$2" "$3" "$(grep -o 'wall_ms=.*' out/$4.log)"
  grep NODE_HASH "out/$4.log" | sed 's/^/    /'
}

run_lock() { # seed nodes end_ms tag
  ./scripts/run_lockstep.sh "$1" "$2" "$3" "out/$4" > "out/$4.log"
  printf "lock seed=%s N=%s end=%sms  %s\n" "$1" "$2" "$3" "$(grep -o 'wall_ms=.*' out/$4.log | head -1)"
  grep NODE_HASH "out/$4.log" | sed 's/^/    /'
}

echo "== N=2 seed=7 twice (pass criterion) =="
run_sim 7 2 100 sim2_a
run_sim 7 2 100 sim2_b
run_lock 7 2 100 lock2_a
run_lock 7 2 100 lock2_b

echo "== N=2 seed=8 (different seed must differ) =="
run_sim 8 2 100 sim2_seed8
run_lock 8 2 100 lock2_seed8

echo "== scaling N=4, N=8 =="
run_sim 7 4 100 sim4_a
run_sim 7 4 100 sim4_b
run_lock 7 4 100 lock4_a
run_lock 7 4 100 lock4_b
run_sim 7 8 100 sim8_a
run_sim 7 8 100 sim8_b
run_lock 7 8 100 lock8_a
run_lock 7 8 100 lock8_b

echo "== longer horizon N=2 end=1000ms twice =="
run_sim 7 2 1000 sim2_long_a
run_sim 7 2 1000 sim2_long_b
run_lock 7 2 1000 lock2_long_a
run_lock 7 2 1000 lock2_long_b
