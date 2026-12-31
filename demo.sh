#!/usr/bin/env bash
# world-balance 60-second quickstart:
#   build -> same seed twice -> inject a fault -> oracle fires -> covloop rounds.
# Self-contained: this checkout, FTLC and make only. Exit 0 = every step passed.
set -euo pipefail
cd "$(dirname "$0")"

T0=$SECONDS
step() { printf '\n== [%s] %s\n' "$1" "$2"; }
run() { printf '$ %s\n' "$*"; "$@"; }

step 0/4 "build with FTLC + doctor"
printf '$ make -j%s\n' "$(nproc 2>/dev/null || echo 4)"
if ! make -j"$(nproc 2>/dev/null || echo 4)" >.wb-demo-build.log 2>&1; then
  cat .wb-demo-build.log
  exit 1
fi
rm -f .wb-demo-build.log
printf 'built wb + harness + oracle + covloop workloads (%ss)\n' "$((SECONDS - T0))"
run ./wb doctor

step 1/4 "same seed twice -> identical trace"
run ./wb run --seed 7 -- ./harness/bin/target transact data.bin 5

step 2/4 "inject a fault: EIO on disk ops at syscall seq 10"
run ./wb seed new --seed 1 --disk-errno EIO@10,15,count=1 --out .wb/fault.seed
run ./wb seed show .wb/fault.seed

step 3/4 "oracle: kvd2i_m0 (buggy) must fire atomicity; logq (clean) must stay quiet"
run ./wb oracle --bin oracle/bin/kvd2i_m0 --ops oracle/seeds/ops.seed \
  --seedfile .wb/fault.seed --expect atomicity
run ./wb oracle --bin oracle/bin/logq --ops oracle/seeds/lq.seed --seed 1 \
  --forbid atomicity,durability,recovery_consistency,monotonicity,idempotence

step 4/4 "coverage-guided seed loop, 100 iters x 2 arms"
run ./wb covloop --iters 100 --reps 1 --arms covbh,blind --out .wb/results_seed.json

printf '\ndemo: OK in %ss\n' "$((SECONDS - T0))"
