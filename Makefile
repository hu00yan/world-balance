# world-balance — FTLC-only build (gcc/clang are never used).
# C/C++ everywhere: the lockstep cluster, the seed twin, differential tools and
# the QEMU/Raft coordinators are all C++23 compiled by FTLC.
FTLC ?= $(shell command -v ftlc 2>/dev/null || echo $(HOME)/ftlc)
CXXFLAGS ?= -std=gnu++23 -O2
# Guest /init binaries run under QEMU's default qemu64 CPU model: no AVX.
GUESTFLAGS ?= -std=gnu++23 -O2 -march=x86-64 -mno-avx

WB_SRCS := $(wildcard src/wb/*.cpp)
WB_HDRS := $(wildcard src/wb/*.hpp)
ORACLE_HDRS := oracle/src/inv.hpp oracle/src/inv.cpp
MUTANTS := 0 1 2 3 4
ORACLE_BINS := oracle/bin/logq $(addprefix oracle/bin/kvd2i_m,$(MUTANTS))

IS_LINUX := $(shell [ "$$(uname -s)" = "Linux" ] && echo 1 || echo 0)

.PHONY: all wb aux harness oracle linear-effect-test covloop clean formal qemu-tree port-check \
  cluster cluster-build cluster-test cluster-verify cluster-time-travel \
  cluster-raft-build cluster-raft-verify cluster-raft3-verify cluster-raft-multiverse \
  raft-demo leak-gate
all: wb harness oracle covloop

wb: $(WB_SRCS) $(WB_HDRS)
	$(FTLC) $(CXXFLAGS) -o wb $(WB_SRCS)

linear-effect-test:
	FTLC=$(FTLC) bash tests/linear_effect_test.sh

harness:
	$(MAKE) -C harness -j4 FTLC=$(FTLC) all

oracle: $(ORACLE_BINS)

oracle/bin/logq: oracle/workload/logq.cpp $(ORACLE_HDRS)
	@mkdir -p oracle/bin
	$(FTLC) $(CXXFLAGS) -o $@ oracle/workload/logq.cpp oracle/src/inv.cpp

oracle/bin/kvd2i_m%: oracle/workload/kvd2i.cpp $(ORACLE_HDRS)
	@mkdir -p oracle/bin
	$(FTLC) $(CXXFLAGS) -DKVD_MUT=$* -o $@ oracle/workload/kvd2i.cpp oracle/src/inv.cpp

covloop: covloop/bin/kvd3

covloop/bin/kvd3: covloop/workload/kvd3.cpp
	@mkdir -p covloop/bin
	$(FTLC) $(CXXFLAGS) -o $@ covloop/workload/kvd3.cpp

# libraries + workloads without rebuilding wb itself (used by `wb build`)
aux: harness oracle covloop

# C++ seed twin (differential reference for wb seed / C tracer / Lean).
seed-twin: seed/bin/seed_twin

seed/bin/seed_twin: seed/seed_twin.cpp tools/wb_util.hpp
	@mkdir -p seed/bin
	$(FTLC) $(CXXFLAGS) -o $@ seed/seed_twin.cpp

# Multi-node deterministic lockstep (C++ engine + QEMU guests; see cluster/README.md).
WB_KERNEL ?= $(CURDIR)/cluster/.cache/vmlinuz-virt
CLUSTER_SRC := cluster/src
CLUSTER_BINS := cluster/bin/multid cluster/bin/wallmulti cluster/bin/verify cluster/bin/scale \
                cluster/bin/coord_qemu cluster/bin/coord_ch cluster/bin/lockstep_test

cluster-build: $(CLUSTER_BINS)
	@mkdir -p cluster/out/qemu_initrd_dir
ifeq ($(IS_LINUX),1)
	$(FTLC) $(GUESTFLAGS) -o cluster/bin/guestd_linux $(CLUSTER_SRC)/guestd.cpp
	cp cluster/bin/guestd_linux cluster/out/qemu_initrd_dir/init
	$(FTLC) $(GUESTFLAGS) -o cluster/bin/guestd_ch_linux $(CLUSTER_SRC)/guestd_ch.cpp
	cd cluster/out/qemu_initrd_dir && echo init | cpio -o -H newc 2>/dev/null | gzip -1 > ../qemu_initrd.cpio.gz
else
	@echo "note: guestd/raftkv are Linux guest binaries; run the QEMU targets on a Linux host"
endif

cluster/bin/%: $(CLUSTER_SRC)/%.cpp $(wildcard $(CLUSTER_SRC)/*.hpp) tools/wb_util.hpp
	@mkdir -p cluster/bin
	$(FTLC) $(CXXFLAGS) -o $@ $<

cluster-test: cluster/bin/lockstep_test
	./cluster/bin/lockstep_test

cluster-kernel:
	sh cluster/scripts/get_kernel.sh "$(WB_KERNEL)"

cluster: cluster-build cluster-test

# Minimal e2e: N=2, 10 ms, same seed twice, QEMU guest hashes must equal each other and the sim.
cluster-verify: cluster-build cluster-kernel
	cd cluster && ./bin/verify --nodes 2 --seed 7 --end-ms 10 --kernel "$(WB_KERNEL)"

# Cluster time travel: savevm at step 200, branch A to end, loadvm, replay branch B; both == straight run.
cluster-time-travel: cluster-build cluster-kernel
	cd cluster && ./bin/verify --nodes 2 --seed 7 --end-ms 100 --kernel "$(WB_KERNEL)" --time-travel-step 200

# Real Raft in three QEMU guests, default config, clock gated by the shared deadline.
RAFT_RUNS ?= 4
RAFT_BINS := cluster/bin/relay cluster/bin/raft_coord cluster/bin/raft_coord3 \
             cluster/bin/raft_branch3 cluster/bin/raft_demo

cluster-raft-build: $(RAFT_BINS) cluster-build cluster-kernel
ifeq ($(IS_LINUX),1)
	$(FTLC) $(GUESTFLAGS) -o cluster/bin/raftkv $(CLUSTER_SRC)/raftkv.cpp
	sh cluster/raft/build_initrd.sh
else
	@echo "note: raftkv is a Linux guest binary; run the Raft targets on a Linux host"
endif

cluster-raft-verify: cluster-raft-build
	cd cluster && ./bin/raft_coord --runs $(RAFT_RUNS) --kernel "$(WB_KERNEL)"

cluster-raft3-verify: cluster-raft-build
	cd cluster && ./bin/raft_coord3 --nodes 3 --runs $(RAFT_RUNS) --max-virtual-ms 12000 --slice-ms 20 --out "$(CURDIR)/cluster/out/raft3_nofault" --kernel "$(WB_KERNEL)"
	cd cluster && ./bin/raft_coord3 --nodes 3 --runs $(RAFT_RUNS) --fault --fault-k 8 --max-virtual-ms 12000 --slice-ms 20 --out "$(CURDIR)/cluster/out/raft3_fault" --kernel "$(WB_KERNEL)"

cluster-raft-multiverse: cluster-raft-build
	cd cluster && ./bin/raft_branch3 --nodes 3 --runs $(RAFT_RUNS) --slice-ms 20 --max-virtual-ms 12000 --out "$(CURDIR)/cluster/out/raft3_branch" --kernel "$(WB_KERNEL)" --expect-a 13bf853ff64d96b6,9e490feaa16bbdf2,a8a2ea79068cdb4e --expect-b 4e543caff6c6ff3f,9bc848d8f8aa111d,a8a2ea79068cdb4e

raft-demo: cluster-raft-build
	cd cluster && ./bin/raft_demo --runs $(RAFT_RUNS) --slice-ms 20 --max-virtual-ms 12000 --out "$(CURDIR)/cluster/out/raft_demo" --kernel "$(WB_KERNEL)"

qemu-tree: qemu/tree/bin/detsim-tree

qemu/tree/bin/detsim-tree: qemu/tree/detsim-tree.cpp tools/wb_util.hpp
	@mkdir -p qemu/tree/bin
	$(FTLC) $(CXXFLAGS) -o $@ $<

leak-gate: all
	FTLC="$(FTLC)" WB="$(CURDIR)/wb" bash harness/tests/leak_gate.sh

# Compile-check every ported C++ tool (FTLC only); outputs go to /tmp so the tree stays clean.
PORT_OUT ?= /tmp/wb-port-check
PORT_CPPS := covloop/src/analyze.cpp qemu/tree/treeguest.cpp deploy/operator/main.cpp \
             kernel/a3/src/apply_rng_patch.cpp kernel/arm64/src/apply_rng_patch.cpp \
             kernel/arm64/src/apply_arm64_misc_patch.cpp kernel/arm64/src/apply_arm64_vdso_patch.cpp \
             kernel/laneA/src/apply_patches.cpp kernel/a2/src/scxrun.cpp kernel/ebpf/probe3.cpp \
             kernel/ebpfos/repro/sched-wake.cpp kernel/ebpfos/repro/run.cpp kernel/ebpfos/repro/redis-bench.cpp \
             qemu/b/exp3.cpp qemu/b/probe.cpp qemu/b2/src/extra.cpp qemu/b2/src/matrix.cpp \
             qemu/b2/src/misc_run.cpp qemu/b2/src/rep_run.cpp qemu/b2/src/runmeas.cpp \
             qemu/b2/src/shapes_run.cpp qemu/b3/src/kbdq.cpp qemu/b3/src/serq.cpp \
             docs/apps/scripts/mc_client.cpp docs/apps/scripts/tidb-wbsql.cpp \
             docs/apps/scripts/tidb-guestinit.cpp docs/apps/scripts/tidb-clock-coord.cpp \
             docs/apps/scripts/py_stdlib_workload.cpp

port-check:
	@mkdir -p $(PORT_OUT)
ifeq ($(IS_LINUX),1)
	@set -e; for f in $(PORT_CPPS); do \
	  n=$$(echo $$f | tr '/.' '__'); \
	  $(FTLC) $(CXXFLAGS) -pthread -o $(PORT_OUT)/$$n $$f; \
	  echo "built $$n"; \
	done
else
	@echo "note: the ported tools target Linux syscalls; run port-check on a Linux host"
endif

clean:
	rm -f wb
	rm -rf harness/bin oracle/bin covloop/bin cluster/bin seed/bin formal/bin formal/diff/bin
	rm -rf $(PORT_OUT)

# Lean 4 proofs (Detsim, Seed parser/hash, Oracle invariants) + axiom audit +
# witness checks + C++ differential.  Requires elan/lake; see formal/README.md.
formal:
	cd formal && bash verify.sh
