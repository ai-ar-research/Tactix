/* Optional reasoning at CDCL decision boundaries. The controller contains
 * only values. Copy it together with an observation to replay a decision.
 * It has no authority to run a rule, change a guard or inspect a proof. */
#ifndef TACTIX_SCHEDULE_H_INCLUDED
#define TACTIX_SCHEDULE_H_INCLUDED

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  TACTIX_SCHED_SEARCH, TACTIX_SCHED_WALK, TACTIX_SCHED_REPHASE,
  TACTIX_SCHED_PROBE, TACTIX_SCHED_ELIMINATE, TACTIX_SCHED_AFFINE,
  TACTIX_SCHED_GRAPH, TACTIX_SCHED_FX, TACTIX_SCHED_FACTOR,
  TACTIX_SCHED_ER, TACTIX_SCHED_AFFINE_STEP, TACTIX_SCHED_STRUCTURE, TACTIX_SCHED_COUNT
} tactix_schedule_arm;

#define TACTIX_OFFER(arm) (1u << (arm))

typedef struct {
  uint64_t conflicts, ticks, switches;
  int stable;
  uint32_t level;
} tactix_schedule_progress;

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
  uint64_t calls, adjusted, skipped, work, cost;
  uint64_t observed_cost, observed_search, resume;
  unsigned share;
  int trial, blocked;
} tactix_schedule_account;

/* Zero initialize for native scheduling. Each solver owns one instance.
 * Only completed observations can train a subsequent reservation. */
typedef struct {
  int adaptive, trace;
  tactix_schedule_account accounts[TACTIX_SCHED_COUNT];
  tactix_schedule_progress start;
  uint64_t ticks[2], conflicts[2];
  uint64_t full_restarts, partial_restarts;
  unsigned pending;
  int started;
} tactix_schedule;

struct tactix_solver;
tactix_schedule_sample tactix_schedule_read(struct tactix_solver *, tactix_schedule_arm);

/* Select only from a legal offer set. A phase's rule meters are bound
 * later, after any earlier actions that can change their reference. */
tactix_schedule_arm tactix_schedule_select(tactix_schedule *, unsigned offers,
                                           tactix_schedule_progress);
tactix_schedule_choice tactix_schedule_budget(tactix_schedule *, tactix_schedule_arm,
                                              uint64_t native, uint64_t conflicts);
void tactix_schedule_complete(tactix_schedule *, tactix_schedule_choice,
                              tactix_schedule_sample before, tactix_schedule_sample after);
void tactix_schedule_settle(tactix_schedule *, tactix_schedule_progress);

/* One optional propagation service at an authenticated fixpoint. Existing
 * reasons must always be delivered, even if future work is deferred. */
static inline int tactix_schedule_step(tactix_schedule *s, tactix_schedule_progress p, int owed) {
  return owed || (!s->adaptive && !s->trace) ||
         tactix_schedule_select(s, TACTIX_OFFER(TACTIX_SCHED_AFFINE_STEP), p) ==
             TACTIX_SCHED_AFFINE_STEP;
}

/* Rule meters are not interchangeable. The first Factor grant, the FX
 * effort floor, the shared forward meter and the BVE ramp retain their
 * native meanings. Pass the allowance remaining on this occurrence. */
uint64_t tactix_schedule_rule(tactix_schedule *, tactix_schedule_arm phase,
    const char *rule, uint64_t native, uint64_t conflicts, unsigned exhausted);
void tactix_schedule_slot(const tactix_schedule *, const char *rule, uint64_t conflicts,
                          uint64_t meter, uint64_t limit, int admitted, unsigned *exhausted);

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
  return s->adaptive || s->trace;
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

/* Kissat has two strict deadlines and two inclusive ones. Skip ordinary
 * menu construction until the earliest possible admission in this episode. */
static inline uint64_t tactix_schedule_deadline(uint64_t rephase, uint64_t probe,
                                               uint64_t rounds, uint64_t eliminate) {
  rephase += rephase != UINT64_MAX;
  probe += rounds && probe != UINT64_MAX;
  const uint64_t first = probe < eliminate ? probe : eliminate;
  return first < rephase ? first : rephase;
}

#ifdef __cplusplus
}
#endif
#endif
