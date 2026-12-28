/* A plan is a standing request. Every opportunity still needs a fresh
 * guard. A zero plan inherits the configured policy and all its clocks. */
#ifndef TACTIX_PLAN_H_INCLUDED
#define TACTIX_PLAN_H_INCLUDED

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  TACTIX_SCHED_SEARCH, TACTIX_SCHED_WALK, TACTIX_SCHED_REPHASE,
  TACTIX_SCHED_PROBE, TACTIX_SCHED_ELIMINATE, TACTIX_SCHED_AFFINE,
  TACTIX_SCHED_GRAPH, TACTIX_SCHED_FX, TACTIX_SCHED_FACTOR,
  TACTIX_SCHED_ER, TACTIX_SCHED_AFFINE_STEP, TACTIX_SCHED_STRUCTURE,
  TACTIX_SCHED_LUCKY, TACTIX_SCHED_AFFINE_ROOT, TACTIX_SCHED_FAST_ELIMINATE,
  TACTIX_SCHED_PROGRAM,
  TACTIX_SCHED_COUNT
} tactix_schedule_arm;

#define TACTIX_OFFER(arm) (1u << (arm))

typedef struct {
  uint64_t conflicts, ticks, switches;
  int stable;
  uint32_t level;
} tactix_schedule_progress;

/* Zero inherits each native axis independently. */
typedef enum { TACTIX_BRANCH_NATIVE, TACTIX_BRANCH_VMTF, TACTIX_BRANCH_EVSIDS } tactix_branch_order;
typedef enum { TACTIX_RESTART_NATIVE, TACTIX_RESTART_GLUE, TACTIX_RESTART_RELUCTANT } tactix_restart_order;
typedef enum {
  TACTIX_PHASE_NATIVE, TACTIX_PHASE_SAVED, TACTIX_PHASE_TARGET,
  TACTIX_PHASE_POSITIVE, TACTIX_PHASE_NEGATIVE, TACTIX_PHASE_ROTATE
} tactix_phase_order;

typedef struct {
  uint8_t branch, restart, phase;
} tactix_search_profile;

/* -1 defers, 0 inherits, 1..1000 caps the native allowance in per mille.
 * Atomic work is either admitted in full or deferred. Higher priority
 * wins between simultaneous offers. Search is a fallback unless given
 * positive priority, in which case it defers lower-ranked arms. */
typedef struct {
  uint64_t after_conflicts;
  int16_t effort, priority;
} tactix_directive;

#define TACTIX_PLAN_RULES 64
typedef struct {
  tactix_directive arm[TACTIX_SCHED_COUNT];
  tactix_directive rule[TACTIX_PLAN_RULES]; /* indexed by public rule id */
  /* One-shot early invitations to Probe, Eliminate or Rephase. Use each
   * arm's after_conflicts as its earliest conflict. Clear on acceptance.
   * Rank Walk above Rephase to prefer a walk even outside its usual slot. */
  uint32_t request;
  uint32_t omit_lucky; /* bit i for Lucky instance i, bit 31 for the cascade */
  int8_t lucky_priority[32]; /* stable within the original and propagated windows */
  uint32_t program, advances; /* one-based choice, atomic advances per root, zero pauses */
  /* Optional work controls. Zero keeps the ordinary behavior. */
  uint8_t factor_preview, er_smaller_row;
  tactix_search_profile search;
  uint64_t review_ticks; /* 0 uses the strategy's minimum effort reference */
} tactix_plan;

struct tactix_schedule;
struct tactix_solver;
struct tactix_online_executor;

/* Caller-owned root work. A configured executor carries its own immutable
 * step settings, cursors and budgets. A null executor denotes one exact
 * extension request, with the gate and signed operands of tactix_define_extension.
 * Keep these handles and the menu alive until the solve returns. */
typedef struct {
  struct tactix_online_executor *executor;
  int gate, left, right;
} tactix_root_work;
typedef struct {
  uint64_t rephase, probe, eliminate;
} tactix_phase_deadlines;
/* Progress omits the linear clause census and guard queries. The omitted
 * clauses, applicable and lucky fields are zero, not eligibility evidence.
 * Both views allow the same plans. The executor checks each action afresh. */
enum { TACTIX_VIEW_FULL, TACTIX_VIEW_PROGRESS };
typedef struct {
  const struct tactix_schedule *history;
  tactix_schedule_progress search;
  uint64_t decisions, propagations, roots, variables, clauses;
  /* Reference conflict clocks before guards. UINT64_MAX means unarmed,
   * including Eliminate before preprocessing establishes its limit. */
  tactix_phase_deadlines native_due;
  uint64_t applicable; /* current public rule guards, bit i = rule i */
  uint32_t lucky; /* Lucky instance guards at this boundary */
  int verdict; /* only on final observation, 0 if interrupted */
  uint32_t view;
} tactix_observation;

/* The callback receives a read-only view and a copy of the current
 * plan. Return nonzero to accept the replacement. A rejected or malformed
 * plan stops with UNKNOWN. The final notification has a null output.
 * All pointers are borrowed for this call. Do not reenter the solver. */
typedef struct {
  void *state;
  int (*choose)(void *, const tactix_observation *, tactix_plan *);
  const tactix_root_work *menu;
  uint32_t count;
  uint32_t view; /* Fixed through the final notification. Zero requests the full view. */
} tactix_planner;

static inline int tactix_planner_valid(const tactix_planner *p) {
  return !p || (p->choose && p->view <= TACTIX_VIEW_PROGRESS);
}

int tactix_solve_planned(struct tactix_solver *, const tactix_planner *);

#ifdef __cplusplus
}
#endif
#endif
