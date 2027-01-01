# world-balance — FTLC-only build (gcc/clang are never used).
FTLC ?= $(shell command -v ftlc 2>/dev/null || echo $(HOME)/ftlc)
CXXFLAGS ?= -std=gnu++23 -O2

WB_SRCS := $(wildcard src/wb/*.cpp)
WB_HDRS := $(wildcard src/wb/*.hpp)
ORACLE_HDRS := oracle/src/inv.hpp oracle/src/inv.cpp
MUTANTS := 0 1 2 3 4
ORACLE_BINS := oracle/bin/logq $(addprefix oracle/bin/kvd2i_m,$(MUTANTS))

.PHONY: all wb aux harness oracle linear-effect-test covloop clean formal cluster cluster-build cluster-test cluster-verify cluster-time-travel cluster-raft-build cluster-raft-verify cluster-raft3-verify cluster-raft-multiverse raft-demo leak-gate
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

# Multi-node deterministic lockstep (Go engine + QEMU guests; see cluster/README.md).
GO ?= go
WB_KERNEL ?= $(CURDIR)/cluster/.cache/vmlinuz-virt

cluster-build:
	cd cluster && $(GO) build -o bin/multid ./cmd/multid
	cd cluster && $(GO) build -o bin/wallmulti ./cmd/wallmulti
	cd cluster && GOOS=linux GOARCH=amd64 CGO_ENABLED=0 $(GO) build -trimpath -ldflags='-s -w' -o bin/guestd_linux ./cmd/guestd
	mkdir -p cluster/out/qemu_initrd_dir
	cp cluster/bin/guestd_linux cluster/out/qemu_initrd_dir/init
	cd cluster/out/qemu_initrd_dir && echo init | cpio -o -H newc 2>/dev/null | gzip -1 > ../qemu_initrd.cpio.gz

cluster-test:
	cd cluster && $(GO) test ./...

cluster-kernel:
	sh cluster/scripts/get_kernel.sh "$(WB_KERNEL)"

cluster: cluster-build cluster-test

# Minimal e2e: N=2, 10 ms, same seed twice, QEMU guest hashes must equal each other and the sim.
cluster-verify: cluster-build cluster-kernel
	cd cluster && WB_KERNEL="$(WB_KERNEL)" python3 scripts/verify.py --nodes 2 --seed 7 --end-ms 10 --kernel "$(WB_KERNEL)"

# Cluster time travel: savevm at step 200, branch A to end, loadvm, replay branch B; both == straight run.
cluster-time-travel: cluster-build cluster-kernel
	cd cluster && WB_KERNEL="$(WB_KERNEL)" python3 scripts/verify.py --nodes 2 --seed 7 --end-ms 100 --kernel "$(WB_KERNEL)" --time-travel-step 200

# Real Raft in two QEMU guests, default config, clock gated by the shared deadline.
RAFT_RUNS ?= 4
cluster-raft-build: cluster-build cluster-kernel
	cd cluster/raft && GOOS=linux GOARCH=amd64 CGO_ENABLED=0 $(GO) build -trimpath -ldflags='-s -w' -o ../bin/raftkv . && $(GO) build -o ../bin/relay ./relay
	sh cluster/raft/build_initrd.sh
cluster-raft-verify: cluster-raft-build
	cd cluster/raft && WB_KERNEL="$(WB_KERNEL)" python3 raft_clock_coord.py --runs $(RAFT_RUNS) --kernel "$(WB_KERNEL)"
cluster-raft3-verify: cluster-raft-build
	cd cluster/raft && WB_KERNEL="$(WB_KERNEL)" python3 raft_clock_coord3.py --nodes 3 --runs $(RAFT_RUNS) --max-virtual-ms 12000 --slice-ms 20 --out "$(CURDIR)/cluster/out/raft3_nofault" --kernel "$(WB_KERNEL)"
	cd cluster/raft && WB_KERNEL="$(WB_KERNEL)" python3 raft_clock_coord3.py --nodes 3 --runs $(RAFT_RUNS) --fault --fault-k 8 --max-virtual-ms 12000 --slice-ms 20 --out "$(CURDIR)/cluster/out/raft3_fault" --kernel "$(WB_KERNEL)"
cluster-raft-multiverse: cluster-raft-build
	cd cluster/raft && WB_KERNEL="$(WB_KERNEL)" python3 raft_clock_branch3.py --nodes 3 --runs $(RAFT_RUNS) --slice-ms 20 --max-virtual-ms 12000 --out "$(CURDIR)/cluster/out/raft3_branch" --kernel "$(WB_KERNEL)" --expect-a 13bf853ff64d96b6,9e490feaa16bbdf2,a8a2ea79068cdb4e --expect-b 4e543caff6c6ff3f,9bc848d8f8aa111d,a8a2ea79068cdb4e
raft-demo: cluster-raft-build
	cd cluster/raft && WB_KERNEL="$(WB_KERNEL)" python3 -u raft_demo.py --runs $(RAFT_RUNS) --slice-ms 20 --max-virtual-ms 12000 --out "$(CURDIR)/cluster/out/raft_demo" --kernel "$(WB_KERNEL)"

leak-gate: all
	FTLC="$(FTLC)" WB="$(CURDIR)/wb" bash harness/tests/leak_gate.sh

clean:
	rm -f wb
	rm -rf harness/bin oracle/bin covloop/bin

# Lean 4 proofs (Detsim, Seed parser/hash, Oracle invariants) + axiom audit +
# witness checks + Python differential.  Requires elan/lake; see formal/README.md.
formal:
	cd formal && bash verify.sh
