#!/bin/sh
# End-to-end check for the eBPFOS 7.1.8 copy_table+0x8f LA57 issue.
#
#   kernel/ebpfos/verify.sh                        # bundle arms only (crash + no5lvl)
#   kernel/ebpfos/verify.sh --with-patched-kernel  # also build + boot patched 5-level kernel
#   PATCHED_IMAGE=/path/bzImage kernel/ebpfos/verify.sh
#
# Needs an x86-64 host with /dev/kvm and the bundle fetched (setup.sh runs on demand).
# Exit code 0 only when every executed arm matches its expected result.
set -eu
ROOT=$(cd "$(dirname "$0")" && pwd)
EBPFOS_HOME=${EBPFOS_HOME:-$HOME/ebpfos-kit}
REPO="$EBPFOS_HOME/ebpfos"
BUNDLE="$EBPFOS_HOME/bundle"
EBPFOS="$REPO/.venv/bin/ebpfos"
BUILD_PATCHED=0
PATCHED_IMAGE=${PATCHED_IMAGE:-}
for arg in "$@"; do
  case "$arg" in
    --with-patched-kernel) BUILD_PATCHED=1 ;;
    --image=*) PATCHED_IMAGE=${arg#--image=} ;;
    *) echo "usage: $0 [--with-patched-kernel] [--image=PATH]" >&2; exit 2 ;;
  esac
done

if [ ! -f "$BUNDLE/manifest.json" ] || [ ! -x "$EBPFOS" ]; then
  "$ROOT/setup.sh"
fi
if [ "$BUILD_PATCHED" = 1 ]; then
  PATCHED_IMAGE=$("$ROOT/build-patched-kernel.sh" | tail -n 1)
fi

WORK=$(mktemp -d "${WORK_ROOT:-/tmp}/ebpfos-fix-XXXXXX")
SRC="$WORK/src"
mkdir -p "$SRC"
cp "$ROOT/repro/sched.c" "$ROOT/repro/cat_sched.json" "$SRC/"
FTLC=${FTLC:-$HOME/ftlc}
"$FTLC" -O2 -pthread -o "$SRC/run" "$ROOT/repro/run.cpp"
(cd "$SRC" && "$EBPFOS" --bundle "$BUNDLE" component build \
  sched.c:select_task_rq_fair --catalog cat_sched.json --out sched.component)

# boot NAME IMAGE KERNEL_ARGS -> writes $WORK/out-NAME (CLI output), NAME.rc, NAME.log
# Each arm gets its own directory with only the repro files, so the guest initrd stays small.
boot() {
  name=$1; image=$2; kargs=$3
  run="$WORK/run-$name"
  out="$WORK/out-$name"
  mkdir -p "$run"
  cp -r "$SRC/." "$run/"
  set +e
  (
    cd "$run"
    if [ -n "$image" ]; then
      EBPFOS_KERNEL_ARGS="$kargs" timeout 300 "$EBPFOS" --bundle "$BUNDLE" vm \
        --current-cli --kernel-image "$image" --out "$out" \
        --command './run'
    else
      EBPFOS_KERNEL_ARGS="$kargs" timeout 300 "$EBPFOS" --bundle "$BUNDLE" vm \
        --current-cli --image aot --out "$out" \
        --command './run'
    fi
  ) > "$WORK/$name.log" 2>&1
  echo $? > "$WORK/$name.rc"
  set -e
}

serial_of() {
  for p in "$WORK/out-$1/vm-serial.log.gz" "$WORK/out-$1/vm/serial.log.gz"; do
    [ -f "$p" ] && { echo "$p"; return 0; }
  done
  return 1
}

stdout_of() {
  for p in "$WORK/out-$1/vm/stdout.gz" "$WORK/out-$1/vm/stdout.log.gz"; do
    [ -f "$p" ] && { echo "$p"; return 0; }
  done
  return 1
}

result=0
echo "== 1. unpatched bundle: expect copy_table Oops on la57 guests =="
boot crash "" ""
serial=$(serial_of crash || true)
if [ -n "$serial" ] && gzip -dc "$serial" | grep -q 'copy_table+0x8f'; then
  echo "PASS: guest Oops copy_table+0x8f (rc=$(cat "$WORK/crash.rc"))"
elif [ "$(cat "$WORK/crash.rc")" != 0 ]; then
  echo "FAIL: guest exited rc=$(cat "$WORK/crash.rc") without the expected copy_table+0x8f"
  result=1
else
  echo "SKIP: no crash (this guest did not use 5-level paging; needs la57)"
fi

echo "== 2. same bundle with EBPFOS_KERNEL_ARGS=no5lvl: expect publish rc 0 =="
boot no5lvl "" no5lvl
out=$(stdout_of no5lvl || true)
if [ "$(cat "$WORK/no5lvl.rc")" = 0 ] && [ -n "$out" ] &&
   gzip -dc "$out" | grep -q 'publish sched.component.*-> 0'; then
  echo "PASS: publish rc 0, RESULT_JSON present"
else
  echo "FAIL: rc=$(cat "$WORK/no5lvl.rc")"
  result=1
fi

echo "== 2b. second no5lvl boot: expect normalized output byte-identical =="
boot no5lvl2 "" no5lvl
out1=$(stdout_of no5lvl || true)
out2=$(stdout_of no5lvl2 || true)
if [ "$(cat "$WORK/no5lvl2.rc")" = 0 ] && [ -n "$out1" ] && [ -n "$out2" ]; then
  gzip -dc "$out1" | sed -E 's/[0-9a-f]{32}/<id>/g' > "$WORK/norm-1"
  gzip -dc "$out2" | sed -E 's/[0-9a-f]{32}/<id>/g' > "$WORK/norm-2"
  if cmp -s "$WORK/norm-1" "$WORK/norm-2" && grep -q '^RESULT_JSON ' "$WORK/norm-1"; then
    echo "PASS: two boots normalized output identical (sha256 $(sha256sum "$WORK/norm-1" | cut -d' ' -f1))"
  else
    echo "FAIL: two boots differ"
    diff -u "$WORK/norm-1" "$WORK/norm-2" | head -20 || true
    result=1
  fi
else
  echo "FAIL: second boot rc=$(cat "$WORK/no5lvl2.rc")"
  result=1
fi

if [ -n "$PATCHED_IMAGE" ]; then
  echo "== 3. patched kernel ($PATCHED_IMAGE): expect publish rc 0 in 5-level mode =="
  boot patched "$PATCHED_IMAGE" ""
  out=$(stdout_of patched || true)
  if [ "$(cat "$WORK/patched.rc")" = 0 ] && [ -n "$out" ] &&
     gzip -dc "$out" | grep -q 'publish sched.component.*-> 0' &&
     gzip -dc "$out" | grep -q 'max_arch_pfn = 0x10000000000'; then
    echo "PASS: patched 5-level kernel publishes and rolls back"
  else
    echo "FAIL: rc=$(cat "$WORK/patched.rc")"
    [ -n "$out" ] && gzip -dc "$out" | head -5 || true
    result=1
  fi
fi

echo "work dir: $WORK"
[ "$result" = 0 ] && echo "ALL PASS" || echo "FAILURES"
exit "$result"
