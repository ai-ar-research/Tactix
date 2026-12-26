/* Optional reasoning at CDCL decision boundaries. The controller contains
 * only values. Copy it together with an observation to replay a decision.
 * It has no authority to run a rule, change a guard or inspect a proof. */
#ifndef TACTIX_SCHEDULE_H_INCLUDED
#define TACTIX_SCHEDULE_H_INCLUDED

#include "tactix_plan.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Cost is cumulative variable work priced in search ticks. Setup is
 * charged once from the entry image. Work stays in the action's own units. */
typedef struct {
  tactix_schedule_progress search;
  uint64_t cost, setup, work, edits, roots, results;
  int available;
} tactix_schedule_sample;

typedef struct {
  tactix_schedule_arm arm;
  uint64_t native, grant;
} tactix_schedule_choice;

typedef struct {
  uint64_t runs, last_tick, last_conflict, price, idle, saving, credit;
  uint64_t offers, calls, adjusted, skipped, declined, work, cost, last_native, last_grant;
  uint64_t observed_cost, observed_search, resume, proposed_cost, proposed_search;
  unsigned share;
  uint64_t publications, later_conflicts, later_ticks, later_expected;
  unsigned bundle;
  int trial, blocked;
} tactix_schedule_account;

/* Zero initialize for native scheduling. Each solver owns one instance.
 * Only completed observations can train a subsequent reservation. */
typedef struct {
  uint64_t offers, runs, granted, work, effects;
} tactix_rule_history;

/* The last typed action keeps its own work currency. The selected
 * executor also exposes cumulative spending by step. */
typedef struct {
  uint64_t step, work, applications;
  uint32_t program, rule;
  int unit, status, changed, complete, output;
} tactix_program_result;

typedef struct tactix_schedule {
  int adaptive, trace;
  tactix_schedule_account accounts[TACTIX_SCHED_COUNT];
  tactix_schedule_progress start, phase_start;
  tactix_schedule_arm phase;
  int startup;
  uint64_t ticks[2], conflicts[2];
  uint64_t full_restarts, partial_restarts;
  unsigned pending;
  int started;
  tactix_plan plan;
  uint64_t minimum, reviews, next_review, last_review, since, proposals;
  uint64_t applied, passed, max_lag, rotations;
  tactix_search_profile installed;
  unsigned ready, withheld;
  int external;
  tactix_rule_history rules[TACTIX_PLAN_RULES];
  uint32_t lucky_offers, lucky_runs;
  uint64_t lucky_ticks[32];
  tactix_program_result last;
} tactix_schedule;

/* Only solve entry and propagated full restarts may replace a plan.
 * Reading a snapshot and executing a pre-approved rule never call a planner. */
int tactix_schedule_review(tactix_schedule *, const tactix_planner *, tactix_observation);
/* Execute the selected root work at a propagated handoff. Zero resumes the
 * ordinary loop, 10/20 are verdicts and a negative result stops the solve. */
int tactix_schedule_execute(struct tactix_solver *, tactix_schedule *, const tactix_planner *);
tactix_observation tactix_schedule_observe(struct tactix_solver *);
static inline int tactix_schedule_due_review(const tactix_schedule *s, uint64_t conflicts,
                                             uint64_t ticks) {
  return (s->ready || s->external) && ticks >= s->next_review && conflicts > s->last_review;
}
static inline int tactix_schedule_allows(const tactix_schedule *s, tactix_schedule_arm arm,
                                         uint64_t conflicts) {
  if ((unsigned)arm >= TACTIX_SCHED_COUNT) return 0;
  const tactix_directive *action = &s->plan.arm[arm];
  return arm == TACTIX_SCHED_SEARCH ||
         (action->effort >= 0 && (s->plan.arm[TACTIX_SCHED_SEARCH].priority <= 0 ||
          action->priority >= s->plan.arm[TACTIX_SCHED_SEARCH].priority) &&
          conflicts >= action->after_conflicts);
}
/* An early request changes timing, never legality or the Reduce boundary. */
static inline int tactix_schedule_requested(const tactix_schedule *s, tactix_schedule_arm arm,
                                             uint64_t conflicts) {
  return (unsigned)arm < TACTIX_SCHED_COUNT && (s->plan.request & TACTIX_OFFER(arm)) &&
         tactix_schedule_allows(s, arm, conflicts);
}
static inline int tactix_schedule_walk_slot(const tactix_schedule *s, int native) {
  return native || s->plan.arm[TACTIX_SCHED_WALK].priority >
                     s->plan.arm[TACTIX_SCHED_REPHASE].priority;
}
/* Certificate closure separates two sets of independent startup actions.
 * A configured owner still needs its instance guard immediately before use. */
typedef struct {
  int ramsey, count, matching, quotient;
  int signed_cardinality, exact_cover, independent_set, stconn, balanced_signature;
  int fermat, cerny, lookup, simon, parity, onehot;
} tactix_startup_settings;

typedef struct {
  unsigned instance;
  int terminal; /* 0 accepts either checked verdict */
  const char *label, *begin, *end;
} tactix_startup_action;

typedef enum { TACTIX_ORIGINAL, TACTIX_IMPORTED, TACTIX_DIRECT_CSP, TACTIX_ONEHOT } tactix_startup_window;
uint32_t tactix_schedule_window(tactix_startup_settings, tactix_startup_window);
const tactix_startup_action *tactix_schedule_owner(const tactix_schedule *, uint32_t *remaining);

#define TACTIX_PLAN_CASCADE 31
int tactix_schedule_lucky(tactix_schedule *, unsigned instance, uint64_t conflicts);
void tactix_schedule_record_lucky(tactix_schedule *, unsigned instance, tactix_schedule_sample,
                                  tactix_schedule_sample, int verdict);
int tactix_schedule_phase(struct tactix_solver *, int variable, unsigned phase, int rotation);
/* Resolve a search profile to a TACTIX_WARMUP_PHASE_* argument. The
 * native forced sign applies only when the profile inherits phase choice.
 * An unknown phase returns ~0u, which WARMUP rejects. */
unsigned tactix_schedule_warmup(unsigned phase, int rotation, int native_sign);
static inline int tactix_schedule_reluctant(tactix_search_profile profile, int stable) {
  return profile.restart ? profile.restart == TACTIX_RESTART_RELUCTANT : stable;
}
int tactix_schedule_admit(tactix_schedule *, int rule, uint64_t conflicts);

/* Sort requests, never the executor's live entries. Use rule -1 as a
 * barrier where follow-ups or a shared transaction constrain ordering. */
typedef struct { int rule; unsigned index; } tactix_slot_order;
void tactix_schedule_order(const tactix_schedule *, tactix_slot_order *, unsigned count);
static inline tactix_phase_deadlines tactix_schedule_deadlines(
    uint64_t rephase, uint64_t probe, uint64_t rounds, uint64_t eliminate) {
  const tactix_phase_deadlines d = {
      rephase + (rephase != UINT64_MAX), probe + (rounds && probe != UINT64_MAX), eliminate};
  return d;
}
uint64_t tactix_schedule_next(const tactix_schedule *, uint64_t rephase, uint64_t probe,
                             uint64_t rounds, uint64_t eliminate);

struct tactix_solver;
tactix_schedule_sample tactix_schedule_read(struct tactix_solver *, tactix_schedule_arm);

/* Rank simultaneous opportunities. Taking one does not authorize it.
 * Recheck its current guards and meters before execution. */
#define TACTIX_RESTART_SERVICES (TACTIX_OFFER(TACTIX_SCHED_AFFINE) | \
    TACTIX_OFFER(TACTIX_SCHED_GRAPH) | TACTIX_OFFER(TACTIX_SCHED_ER))
static inline unsigned tactix_schedule_services(const tactix_schedule *s, uint64_t keep) {
  return TACTIX_RESTART_SERVICES | (!keep && s->plan.program && s->plan.advances
      ? TACTIX_OFFER(TACTIX_SCHED_PROGRAM) : 0u);
}
tactix_schedule_arm tactix_schedule_take(const tactix_schedule *, unsigned *remaining);

/* Select only from a legal offer set. A phase's rule meters are bound
 * later, after any earlier actions that can change their reference. */
tactix_schedule_arm tactix_schedule_select(tactix_schedule *, unsigned offers,
                                           tactix_schedule_progress);
tactix_schedule_choice tactix_schedule_budget(tactix_schedule *, tactix_schedule_arm,
                                              uint64_t native, uint64_t conflicts);
/* Startup and nested passes do not advance the CDCL progress baseline.
 * Close a phase with the matching complete, including on early exits. */
void tactix_schedule_start_search(tactix_schedule *, tactix_schedule_progress);
void tactix_schedule_begin_phase(tactix_schedule *, tactix_schedule_arm, tactix_schedule_progress);
void tactix_schedule_complete(tactix_schedule *, tactix_schedule_choice,
                              tactix_schedule_sample before, tactix_schedule_sample after);
void tactix_schedule_settle(tactix_schedule *, tactix_schedule_progress);

/* The graph constructor has several stages. Only Window normally slices
 * its own work. A policy may shorten any stage and yield after that slice. */
typedef struct {
  tactix_schedule_sample sample;
  uint64_t limit;
  int window;
} tactix_graph_slice;
tactix_graph_slice tactix_schedule_graph_read(struct tactix_solver *);
static inline int tactix_schedule_graph_bounded(tactix_graph_slice step,
                                                 tactix_schedule_choice dose) {
  return step.window || dose.grant < dose.native;
}
static inline int tactix_schedule_graph_continue(tactix_schedule *s, tactix_schedule_choice dose,
                                                  tactix_graph_slice before, tactix_graph_slice after) {
  tactix_schedule_complete(s, dose, before.sample, after.sample);
  /* Repeating an unchanged Window with no paid work cannot advance it. */
  return dose.grant == dose.native &&
      !(before.window && after.window && before.sample.work == after.sample.work);
}

/* Cheap at a full restart. A pending observation earns a whole native
 * interval before the clock itself may close it. */
int tactix_schedule_checkpoint(tactix_schedule *, tactix_schedule_progress);

/* One optional propagation service at an authenticated fixpoint. Existing
 * reasons must always be delivered, even if future work is deferred. */
static inline int tactix_schedule_step(tactix_schedule *s, tactix_schedule_progress p, int owed) {
  return owed || (!s->adaptive && !s->trace && !s->external) ||
         tactix_schedule_select(s, TACTIX_OFFER(TACTIX_SCHED_AFFINE_STEP), p) ==
             TACTIX_SCHED_AFFINE_STEP;
}

/* Rule meters are not interchangeable. The first Factor grant, the FX
 * effort floor, the shared forward meter and the BVE ramp retain their
 * native meanings. Pass the allowance remaining on this occurrence. */
uint64_t tactix_schedule_rule(tactix_schedule *, tactix_schedule_arm phase,
    int id, const char *rule, uint64_t native, uint64_t conflicts, unsigned exhausted);
void tactix_schedule_slot(tactix_schedule *, int id, const char *rule, uint64_t conflicts,
                          uint64_t start, uint64_t meter, uint64_t limit, int admitted,
                          int effective, unsigned *exhausted);

/* A dose is offered after the ordinary budget, material and delay guards.
 * FX uses the owner's shared meter. Discovery and atomic continuations
 * keep the same ceiling as the ordinary candidate queue. */
typedef struct {
  tactix_schedule_choice factor, fx;
  int preview;
} tactix_schedule_dose;
tactix_schedule_dose tactix_schedule_factor(tactix_schedule *, tactix_schedule_progress,
                                           uint64_t remaining, int offer_fx);

/* At each sweep the last abandoned growth step can fund a read-only
 * estimate. Price a column by the last observed mean, rounded up. */
typedef struct {
  uint64_t grant, per_column;
} tactix_schedule_forecast;

static inline tactix_schedule_forecast tactix_schedule_growth(
    int enabled, uint64_t discarded, uint64_t columns) {
  tactix_schedule_forecast plan = {0, 0};
  if (enabled && discarded && columns) {
    plan.grant = discarded;
    plan.per_column = 1 + (discarded - 1) / columns;
  }
  return plan;
}

void tactix_schedule_resume(tactix_schedule *, tactix_schedule_progress, uint64_t keep);
void tactix_schedule_report(const tactix_schedule *);

/* A structural discovery window renews on progress at a stage boundary.
 * 'granted' and 'consumed' are cumulative, including step overshoot. */
uint64_t tactix_schedule_renew(const tactix_schedule *, uint64_t hard, uint64_t window,
    uint64_t granted, uint64_t consumed, uint64_t units, int effective, int required);

/* The census is indivisible. Its per-pair lookup budget can still be
 * bounded by the smaller live row without dropping any matches. */
typedef struct {
  tactix_schedule_choice batch;
  int smaller_row;
} tactix_schedule_intersection;

static inline tactix_schedule_intersection tactix_schedule_er(
    tactix_schedule *s, tactix_schedule_progress p) {
  tactix_schedule_intersection plan = {{TACTIX_SCHED_SEARCH, 0, 0}, 0};
  if (tactix_schedule_select(s, TACTIX_OFFER(TACTIX_SCHED_ER), p) == TACTIX_SCHED_ER) {
    plan.batch = tactix_schedule_budget(s, TACTIX_SCHED_ER, 1, p.conflicts);
    plan.smaller_row = s->adaptive;
  }
  return plan;
}

/* An ER nomination has no consumer once the automatic policy's window
 * for a first definition has closed. Explicit/eager ER is independent. */
static inline int tactix_schedule_nominate(const tactix_schedule *s,
                                          uint64_t eliminations, uint64_t definitions) {
  return !s->adaptive || !eliminations || definitions;
}

static inline int tactix_schedule_observing(const tactix_schedule *s) {
  return s->adaptive || s->trace || s->external;
}

/* Shared Kissat curve for phase clocks and natural-root services. */
typedef struct {
  uint64_t clauses, probe, eliminate;
  double offset, shift, quadratic, constant;
} tactix_schedule_curve;

typedef struct {
  uint64_t occurrences, next_conflicts, last_ticks;
  uint32_t delay_current, delay_count;
} tactix_schedule_service;

uint64_t tactix_schedule_interval(tactix_schedule_curve, uint64_t rounds, int probe);
void tactix_schedule_advance(tactix_schedule_service *, tactix_schedule_curve, uint64_t conflicts);
void tactix_schedule_judge(tactix_schedule_service *, int fruitful);

static inline uint64_t tactix_schedule_reference(tactix_schedule_progress p, uint64_t anchor,
                                                  uint64_t startup, uint64_t minimum) {
  if (!p.conflicts) return startup;
  const uint64_t span = p.ticks > anchor ? p.ticks - anchor : 0;
  return span < minimum ? minimum : span;
}

typedef struct {
  uint64_t next_conflicts, rounds, reductions_mark, marks_mark, fixed_mark;
  uint64_t material_mark, anchor, blocked_episodes;
  int blocked;
} tactix_schedule_clock;

/* The first Probe is a startup invitation. A Reduce blocks both phases
 * for the rest of its conflict, even if their material has changed. */
static inline int tactix_schedule_due(const tactix_schedule_clock *clock, int probe,
                                      uint64_t conflicts, uint64_t last_reduce) {
  return conflicts != last_reduce && (probe || conflicts) &&
         (conflicts > clock->next_conflicts ||
          (conflicts == clock->next_conflicts && (!probe || !clock->rounds)));
}

static inline int tactix_schedule_early_pass(const tactix_schedule *s, int probe,
                                             uint64_t conflicts, uint64_t last_reduce) {
  return conflicts && conflicts != last_reduce &&
         tactix_schedule_requested(s, probe ? TACTIX_SCHED_PROBE : TACTIX_SCHED_ELIMINATE, conflicts);
}

static inline int tactix_schedule_material(tactix_schedule_clock *clock, int probe,
                                           uint64_t reductions, uint64_t marks,
                                           uint64_t fixed, uint64_t material) {
  if (probe ? reductions != clock->reductions_mark
            : marks > clock->marks_mark || fixed > clock->fixed_mark ||
                material > clock->material_mark) return 1;
  if (!clock->blocked) {
    clock->blocked = 1;
    ++clock->blocked_episodes;
  }
  return 0;
}

#ifdef __cplusplus
}
#endif
#endif
