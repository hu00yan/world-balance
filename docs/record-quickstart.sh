#!/usr/bin/env bash
# Re-record the verbatim README quickstart transcript (plain text, no asciinema).
# Runs ./demo.sh from a clean state and writes its stdout+stderr to docs/quickstart-transcript.txt.
set -euo pipefail
cd "$(dirname "$0")/.."
rm -rf .wb covloop/run_plan covloop/results_seed.json
./demo.sh 2>&1 | tee docs/quickstart-transcript.txt
