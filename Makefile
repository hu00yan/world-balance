# world-balance — FTLC-only build (gcc/clang are never used).
FTLC ?= $(shell command -v ftlc 2>/dev/null || echo $(HOME)/ftlc)
CXXFLAGS ?= -std=gnu++23 -O2

WB_SRCS := $(wildcard src/wb/*.cpp)
WB_HDRS := $(wildcard src/wb/*.hpp)
ORACLE_HDRS := oracle/src/inv.hpp oracle/src/inv.cpp
MUTANTS := 0 1 2 3 4
ORACLE_BINS := oracle/bin/logq $(addprefix oracle/bin/kvd2i_m,$(MUTANTS))

.PHONY: all wb aux harness oracle covloop clean formal
all: wb harness oracle covloop

wb: $(WB_SRCS) $(WB_HDRS)
	$(FTLC) $(CXXFLAGS) -o wb $(WB_SRCS)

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

clean:
	rm -f wb
	rm -rf harness/bin oracle/bin covloop/bin

# Lean 4 proofs (Detsim, Seed parser/hash, Oracle invariants) + axiom audit +
# witness checks + Python differential.  Requires elan/lake; see formal/README.md.
formal:
	cd formal && bash verify.sh
