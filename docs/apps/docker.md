# Real application pilot — Docker container runtime (Docker 29.1.3 / containerd / runc 1.3.4)

Run 2027-01-01 on `egress-a` (Ubuntu 24.04, Linux `6.18.0-boxd7` x86_64, 8 vCPU, KVM),
Docker Engine `29.1.3` (`overlayfs`, cgroup v2), containerd + runc `1.3.4-0ubuntu1~24.04.1`,
image `alpine:3.20` (`sha256:d9e853e87e55526f6b2917df91a2115c36dd7c696a35be12163d44e6e2a4b6bc`).
World-balance `main` `eb35d11`, built with FTLC 0.4.22 (`/home/boxd/ftlc`). Kernel lane:
the A4 guest (`~/detsimA4/bzImage.rng2` + `initrd` tree) on the same machine.

**Result: a containerised workload does not come out deterministic under world-balance
today.** The userspace ptrace lane never sees the container: `docker run` only traces the
Go CLI's 9 threads talking to `/var/run/docker.sock`, while dockerd → containerd-shim →
runc → container run outside the trace. Going one level lower (`runc run` directly, so
namespaces and `pivot_root` happen inside the traced process) still fails inside the
simulator: runc's PID-virtualised clone makes the cgroup `cgroup.procs` write fail with
ESRCH. `--sched` stalls in a Go-runtime `nanosleep`/`clock_gettime` loop for both
`docker run` and `runc run`. On the kernel lane (A4) the namespace primitives themselves
are deterministic, and `runc run` gets as far as cloning the container init in its
namespaces before failing on `bpf_prog_query(BPF_CGROUP_DEVICE)`: the A4 kernel is built
with `# CONFIG_CGROUP_BPF is not set`.

## 1. Native baseline (no world-balance)

```sh
sudo docker pull alpine:3.20            # sha256:d9e853e8…
for i in 1 2; do
  mkdir -p vol$i
  sudo docker run --rm -v $PWD/vol$i:/w alpine:3.20 sh -c \
    'echo start; cat /etc/alpine-release; md5sum /etc/alpine-release;
     echo epoch=$(date +%s);
     sha256sum /etc/alpine-release > /w/out.txt; cat /w/out.txt'
done
```

```text
start
3.20.10
7411a4d86882b863bbf99100d319d320  /etc/alpine-release
epoch=1798797596
bf4e4df148b791a0915b623982122ab212b50e0a4b363a8b75fe60e12293ac17  /etc/alpine-release
```

Both repetitions print the same hashes; the epoch is the host wall clock, so it changes
from second to second (this is the clock the *daemon's* container sees, never wb's
virtual `1700000000 + seed*1000 + n`).

## 2. `docker run` under the ptrace lane (plain)

```sh
mkdir -p pt2 pubvol && chmod 777 pubvol
sudo ./wb run --seed 7 --repeat 2 --trace-dir pt2 -- \
  docker run --rm -v /home/boxd/wbapps-docker/pubvol:/w alpine:3.20 sh -c \
  'echo start; cat /etc/alpine-release; md5sum /etc/alpine-release;
   echo epoch=$(date +%s);
   sha256sum /etc/alpine-release > /w/out.txt; cat /w/out.txt'
```

```text
seed   7  plan=0b05667c08e0cfc2  events=0
outdir /home/boxd/wbapps-docker/pt2
rep1   exit=0   events=3992 hash=28d175571e1c2ec1
rep2   exit=0   events=4007 hash=82cd061410bc6742
diff  rep1 vs rep2: DIVERGED
DIVERGE event index 200 (A seq 200, B seq 200)
  A: 200|1|clone3|a0=ptr a1=58 a2=ptr|1000001
  B: 200|1|clone3|a0=ptr a1=58 a2=ptr|2
MISMATCH divergent_events=3777 events_A=3992 events_B=4007
RESULT: DIVERGED
```

Both repetitions succeed (`exit=0`) and the container side effect lands on the host
(`pubvol/out.txt` = `bf4e4df1…`) — but the trace is **only the docker CLI**: 9 pids
(`1..9`), all Go-runtime threads. In `pt2/rep1.trace`:

- 8 `clone3` calls, all with flags `0x1000001`/`2`..`9` (Go OS threads) — no
  `CLONE_NEW*` namespace flags anywhere.
- 3 `connect addrlen=23` calls (the unix socket `/var/run/docker.sock`); everything after
  that is the daemon's work, not traced.
- 0 `mount`, 0 `pivot_root`, 0 `unshare`, 0 `setns` — none of the container setup syscalls
  can ever appear, because runc is a grandchild of dockerd, not of the traced CLI.
- The two reps' output differs only in `epoch=` (real wall clock of the container:
  `1798797614` vs `1798797615`), i.e. the seed and virtual clock never reach the container.

## 3. `docker run` under `--sched`

```sh
sudo timeout 45 ./wb run --seed 7 --sched --repeat 2 --trace-dir sc2 -- \
  docker run --rm -v /home/boxd/wbapps-docker/pubvol2:/w alpine:3.20 sh -c '…'
```

`--sched` never finishes. After 45 s (`timeout`):

- `sc2/rep1.trace` is already 6,489,074 bytes / 106,678 events, growing by ~2 MB per 10 s.
- `sc2/rep1.out` is absent and `pubvol2/` is empty: the container never started.
- The tail is a Go-runtime sleep loop on pid 2:
  `nanosleep sec=0 nsec=10000000 advance_ns=10000000 FAULT=virt_sleep`, `clock_gettime`
  (53,228 clock_gettime / 26,612 nanosleep in the 45 s sample); zero `connect` events.
  The deterministic serial scheduler keeps expiring virtual timers for the sleeping thread
  and never lets the main thread reach the socket open/connect.
- No `connect`/`socket` event appears in the trace at all: it stalls in the CLI's startup
  before the first docker API call.

Kill leftover tracer after a timeout: `sudo pkill -9 -x tracesample` (the `wb` process
dies with `timeout`, its `tracesample --follow` child does not).

## 4. `runc run` directly under the ptrace lane (plain)

Lower the abstraction one level so the namespace/cgroup/pivot_root work happens inside the
traced process:

```sh
cd ~/wbapps-docker
mkdir -p bundle/rootfs
cid=$(sudo docker create alpine:3.20 /bin/true)
sudo docker export $cid | sudo tar -C bundle/rootfs -xf - && sudo docker rm $cid
sudo chown -R boxd:boxd bundle
cd bundle && runc spec
# config.json edits: terminal=false, args = ["/bin/sh","-c","echo start; cat /etc/alpine-release; …"]
cd ..
sudo ./wb run --seed 7 --repeat 2 --trace-dir rpt -- \
  /usr/sbin/runc --root /run/runc-wb run \
  -b /home/boxd/wbapps-docker/bundle wbtest-wb
```

```text
rep1   exit=1   events=1824 hash=bb409a90fdd98aea
rep2   exit=1   events=1713 hash=c789113de3e9bfa9
diff  rep1 vs rep2: DIVERGED   (event 206: clone3 flags 2 vs 1000001)
RESULT: DIVERGED
rep1.out: level=error msg="runc run failed: unable to start container process:
  unable to apply cgroup configuration: failed to write 12:
  write /sys/fs/cgroup/wbtest-wb/cgroup.procs: no such process"
rep2.out: … failed to write 13: write /sys/fs/cgroup/wbtest-wb/cgroup.procs: no such process
```

Without wb the same bundle works natively (`runc run wbtest-native` prints the alpine
hash, `pwd=/`, and the nine `/proc/self/ns/*` links). Under wb:

- runc's own log timestamp is the **virtual** clock (`time="2023-11-14T22:13:20Z"` = seed 7
  epoch `1700000000`): the tracer's virtual clock does reach the traced runc process.
- The container-init child is cloned with namespace flags (it is where the pid
  virtualisation starts); runc then writes the PID it read back from `clone` into
  `cgroup.procs`, and the host cgroup filesystem rejects the virtual PID with ESRCH
  (`failed to write 12`). So no container rootfs/`pivot_root` step is ever reached.
- Divergence is already present at event 206, in the Go runtime's own thread creation.

## 5. `runc run` under `--sched`

```sh
sudo timeout 35 ./wb run --seed 7 --sched --repeat 2 --trace-dir rs -- \
  /usr/sbin/runc --root /run/runc-wb run -b /home/boxd/wbapps-docker/bundle wbtest-wb
```

Same failure mode as dockerd: 5,132,327 bytes / 63,386 events in 35 s, no output, no
`rep1.out`, only pid 1 (main) and pid 2 (Go thread) in the trace. Pid 2 spins
`nanosleep nsec=20000 FAULT=virt_sleep` + `clock_gettime` (42,104 / 21,050) from event 238
onward; pid 1 never runs again after creating its 3 goroutine threads (clone3 at events
206/216/223). The container is never created.

## 6. Kernel lane (A4, `bzImage.rng2`, `ds.wl=`)

### 6.1 Namespace primitives in the guest — MATCH across two boots

Initrd = the A4 initrd tree plus a `/workload_ns` script that runs busybox
`unshare -u -m -i -p -f` and inside it sets hostname, mounts `/proc` and prints the
namespace inodes and a hash:

```sh
qemu-system-x86_64 -m 2048 -smp 1 -kernel ~/detsimA4/bzImage.rng2 -initrd initrd_ns.cpio.gz \
  -append "console=ttyS0 rdinit=/init panic=-1 ds.seed=7 ds.mask=13 ds.scx=1 ds.wl=workload_ns detsim_rng.seed=7" \
  -nographic -no-reboot -enable-kvm -cpu host
```

Two boots, seed 7 — identical:

```text
GUEST_DATE=1700007000
OUTER hostname=(none) pid=67
INNER_HOSTNAME=wbct
INNER_PID=1
INNER_PROCS=1,5,6,7,8,
INNER_NS=pid:[4026532176] uts:[4026532174] mnt:[4026532173]
INNER_MD5=b1946ac92492d2347c6235b4d2611184 -
UNSHARE_RC=0
EFF_DONE status=0
```

Seed 8 (`ds.seed=8 detsim_rng.seed=8`): identical except `GUEST_DATE=1700008000`.
So clone with namespace flags, a fresh pid namespace, `/proc` remount and the namespace
inode numbers are deterministic under the kernel lane.

### 6.2 `runc run` inside the A4 guest — namespaces work, cgroups block

Initrd gains: `/usr/sbin/runc` (+ `libseccomp.so.2`, which `lib/` already carries libc/ld),
the alpine rootfs as `/rootfs`, a bundle `/bundle/config.json` (root.path `/rootfs`,
`linux.resources = {}`, no hooks, no devices), and `/workload_runc`:

```sh
#!/bin/sh
export PATH=/bin:/sbin:/usr/bin:/usr/sbin
cd /
mount -t cgroup2 none /sys/fs/cgroup 2>/dev/null
mkdir -p /run/runc /tmp
echo "GUEST_DATE=$(date +%s)"
/usr/sbin/runc --root /run/runc run --no-pivot -b /bundle wbct
echo "RUNC_RC=$?"
```

Booted with `ds.wl=workload_runc` (same cmdline as above, seed 7):

```text
CONFIG seed=7 mask=13 scx=1 wl=workload_runc fault=
GUEST_DATE=1700007000
WARN[0039] unable to get oom kill count  error="openat2 /sys/fs/cgroup/wbct/memory.events: no such file or directory"
ERRO[0057] runc run failed: unable to start container process: error during container init:
           error setting cgroup config for procHooks process:
           bpf_prog_query(BPF_CGROUP_DEVICE) failed: invalid argument
RUNC_RC=1
EFF_DONE status=0
```

The guest reaches `runc:[2:INIT]` — the container init is cloned inside its namespaces —
and then fails because the A4 kernel has `CONFIG_CGROUPS=y` but
`# CONFIG_CGROUP_BPF is not set` (`~/detsimA4/linux/.config`): the cgroup device filter
cannot be attached. Removing `linux.resources.devices` and passing `--no-pivot` (rootfs is
on an initrd ramdisk) did not avoid the device-BPF call. `CONFIG_USER_NS` is also
unset, so a rootless `runc` (which would skip cgroups) is not an option in this kernel.
While waiting on runc, the guest's own sched_ext watchdog fires after 30 s:
`sched_ext: BPF scheduler "detsched" disabled (runnable task stall)` — the Go runtime's
runqueue pattern trips the A4 scheduler's stall detector and the guest falls back to the
normal scheduler for the rest of the run.

## 7. Gaps (one per line)

1. **Container processes are outside the trace.** `docker run` traces only the docker CLI
   (9 Go threads, pids 1..9); dockerd, containerd-shim and runc are daemons not descended
   from the traced root, so none of their syscalls appear.
2. **The only link between CLI and container is a unix-socket `connect`** to
   `/var/run/docker.sock` (addrlen 23, 3 connects per rep); the socket API is not a
   traceable boundary — the daemon's fd/pid namespace is different from the tracee's.
3. **`CLONE_NEW*` flags never appear in a `docker run` trace**: the clone that creates the
   container's namespaces is performed by runc, not by the CLI.
4. **`pivot_root`, `mount`, `setns`, `unshare` never appear** in the CLI trace (count 0);
   the container's mount namespace, chroot/`pivot_root` and `/proc` are all daemon-side.
5. **`--sched` deadlocks on the Go runtime**: both `docker run` (pid 2, `nanosleep` 10 ms
   `virt_sleep`) and `runc run` (pid 2, `nanosleep` 20 µs) spin in a
   `nanosleep`+`clock_gettime` loop; virtual time advances, the main thread never gets
   scheduled, trace grows without bound (~130 kB/s) and no container is created.
6. **The container clock is the real wall clock, not the virtual one.** `date +%s` inside
   the container returns host wall time (rep1 `1798797614`, rep2 `1798797615`) while the
   traced CLI sees `1700000000 + seed*1000` (`runc`'s own log lines show the virtual
   timestamp). Seed has no observable effect inside the container.
7. **runc under wb cannot create its cgroup**: the namespace-flag clone returns a
   virtualised PID; writing it to `/sys/fs/cgroup/<id>/cgroup.procs` fails with ESRCH
   (`failed to write 12: … no such process`). pid translation exists for `wait4`/`waitid`
   but not for writes to cgroupfs.
8. **Plain ptrace `runc` diverges at event 206** on Go thread-creation order (clone3
   flags 2 vs 0x1000001), 1,614/1,824 events differ; `docker run` plain diverges at event
   200 (1,000,001 vs 2), 3,777/3,992 events differ.
9. **A4 kernel cannot run a real runc container**: `CONFIG_CGROUP_BPF` is off →
   `bpf_prog_query(BPF_CGROUP_DEVICE)` returns EINVAL at procHooks; cgroupfs in the initrd
   is only a bare cgroup2 mount (`memory.events` missing → OOM-count warning);
   `CONFIG_USER_NS` off blocks the rootless path; `CONFIG_OVERLAY_FS` off blocks overlay
   storage (the alpine rootfs had to be unpacked into the initrd as `/rootfs`).
10. **A4 sched_ext watchdog**: Go's runqueue pattern trips
    `detsched disabled (runnable task stall)` after 30 s, dropping the guest to the
    fallback scheduler mid-run.
11. **Leftover tracer on timeout**: after killing `wb`, its `tracesample --follow`
    child stays alive and keeps writing the trace (killed with
    `pkill -9 -x tracesample`).
12. **Not attempted**: `containerd` directly (`ctr`) and Kubernetes pods — the daemon-side
    issue (#1) applies identically; only the CLI/`runc`/A4 paths above were measured.

## 8. Reproduce (summary)

```sh
# egress-a, main eb35d11 built with FTLC:
git clone https://github.com/hu00yan/world-balance && cd world-balance && git checkout eb35d11
make wb harness FTLC=/home/boxd/ftlc
# native: §1 ; ptrace docker: §2 ; sched docker: §3 (timeout 45, then pkill -9 -x tracesample)
# runc bundle: §4 ; runc sched: §5 ; A4 guest: §6.1 (initrd_ns.cpio.gz) / §6.2 (initrd_runc.cpio.gz)
```
