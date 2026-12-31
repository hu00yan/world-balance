# detsim acceptance harness — builds with FTLC only (no gcc/clang anywhere).
FTLC ?= $(shell command -v ftlc 2>/dev/null || echo $(HOME)/ftlc)
BIN  := bin

all: $(BIN)/tracesample $(BIN)/tracediff $(BIN)/snapbranch $(BIN)/speedbench $(BIN)/target $(BIN)/demo_laneA $(BIN)/fasttrace $(BIN)/bpf_probe $(BIN)/sched2

$(BIN):
	mkdir -p $(BIN)

$(BIN)/tracesample: src/tracesample.c src/detsim_ptrace.c src/detsim.h src/syscalls_table.inc | $(BIN)
	$(FTLC) -o $@ src/tracesample.c src/detsim_ptrace.c

$(BIN)/snapbranch: src/snapbranch.c src/detsim_ptrace.c src/detsim.h src/syscalls_table.inc | $(BIN)
	$(FTLC) -o $@ src/snapbranch.c src/detsim_ptrace.c

$(BIN)/speedbench: src/speedbench.c src/detsim_ptrace.c src/detsim.h src/syscalls_table.inc | $(BIN)
	$(FTLC) -o $@ src/speedbench.c src/detsim_ptrace.c

$(BIN)/fasttrace: src/fasttrace.c src/detsim_ptrace.c src/detsim.h src/syscalls_table.inc | $(BIN)
	$(FTLC) -o $@ src/fasttrace.c src/detsim_ptrace.c

$(BIN)/bpf_probe: ebpf/probe_bpf.c | $(BIN)
	$(FTLC) -o $@ ebpf/probe_bpf.c

$(BIN)/tracediff: src/tracediff.c | $(BIN)
	$(FTLC) -o $@ src/tracediff.c

$(BIN)/target: workload/target.c | $(BIN)
	$(FTLC) -o $@ workload/target.c

$(BIN)/demo_laneA: tests/demo_laneA.c src/detsim_trace.h | $(BIN)
	$(FTLC) -o $@ tests/demo_laneA.c

$(BIN)/sched2: workload/sched2.c | $(BIN)
	$(FTLC) -o $@ workload/sched2.c

clean:
	rm -rf $(BIN)

.PHONY: all clean
