/* seed_grammar.h — pure grammar table for detsim-seed v1 event lines.
 * Shared by wb's C++ parser, the ptrace tracer and the seccomp twin. */
#ifndef DETSIM_SEED_GRAMMAR_H
#define DETSIM_SEED_GRAMMAR_H
#include <string.h>

enum sg_op_kind {
  SG_UNKNOWN = 0,
  SG_CLOCK_JUMP,
  SG_DISK_ERRNO,
  SG_NET_LOSS,
  SG_NET_DELAY,
  SG_SCHED_PICK,
  SG_PROC_KILL,
  SG_PROC_PAUSE,
  SG_EFFECT
};

static inline int sg_op_kind(const char *op) {
  if (!op) return SG_UNKNOWN;
  if (!strcmp(op, "clock.jump")) return SG_CLOCK_JUMP;
  if (!strcmp(op, "disk.errno")) return SG_DISK_ERRNO;
  if (!strcmp(op, "net.loss")) return SG_NET_LOSS;
  if (!strcmp(op, "net.delay")) return SG_NET_DELAY;
  if (!strcmp(op, "sched.pick")) return SG_SCHED_PICK;
  if (!strcmp(op, "proc.kill")) return SG_PROC_KILL;
  if (!strcmp(op, "proc.pause")) return SG_PROC_PAUSE;
  if (!strncmp(op, "effect.", 7)) return SG_EFFECT;
  return SG_UNKNOWN;
}

static inline int sg_op_known(const char *op) {
  return sg_op_kind(op) != SG_UNKNOWN;
}

static inline int sg_token_allowed_kind(int kind, const char *k) {
  if (!k) return 0;
  switch (kind) {
    case SG_CLOCK_JUMP:
      return !strcmp(k, "at") || !strcmp(k, "ms") || !strcmp(k, "until");
    case SG_DISK_ERRNO:
      return !strcmp(k, "at") || !strcmp(k, "errno") || !strcmp(k, "ops") ||
             !strcmp(k, "count") || !strcmp(k, "pct") || !strcmp(k, "path") ||
             !strcmp(k, "until");
    case SG_NET_LOSS:
      return !strcmp(k, "at") || !strcmp(k, "pct") || !strcmp(k, "until");
    case SG_NET_DELAY:
      return !strcmp(k, "at") || !strcmp(k, "ms") || !strcmp(k, "until");
    case SG_SCHED_PICK:
      return !strcmp(k, "at") || !strcmp(k, "actor");
    case SG_PROC_KILL:
      return !strcmp(k, "at") || !strcmp(k, "actor") || !strcmp(k, "count") ||
             !strcmp(k, "signal") || !strcmp(k, "until");
    case SG_PROC_PAUSE:
      return !strcmp(k, "at") || !strcmp(k, "actor") || !strcmp(k, "until");
    case SG_EFFECT:
      return !strcmp(k, "at") || !strcmp(k, "value");
    default:
      return 0;
  }
}

static inline int sg_token_allowed(const char *op, const char *k) {
  return sg_token_allowed_kind(sg_op_kind(op), k);
}

#endif
