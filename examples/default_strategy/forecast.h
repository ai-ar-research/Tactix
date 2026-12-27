/* Online forecasts at earned reviews. The caller owns one state per solve.
 * No prediction changes the plan. In particular, an effect is not a reward
 * for the work or evidence that a smaller dose would have been safe. */
#ifndef TACTIX_EXAMPLE_FORECAST_H
#define TACTIX_EXAMPLE_FORECAST_H

#include "tactix_schedule.h"
#include <stdint.h>
#include <string.h>

typedef struct {
  uint64_t samples, hits, work;
  double squared_error, absolute_error;
} forecast_series;

/* Jeffreys smoothing for binary outcomes. Work stays in the series' units. */
static inline double forecast_probability(const forecast_series *f) {
  return (f->hits + 0.5) / (f->samples + 1.0);
}

static inline void forecast_update(forecast_series *f, uint64_t work, int hit) {
  if (!work) return;
  /* Score the forecast available before seeing this example. */
  if (f->samples) {
    const double error = forecast_probability(f) - hit;
    const double difference = (double)f->work / f->samples - work;
    f->squared_error += error * error;
    f->absolute_error += difference < 0 ? -difference : difference;
  }
  ++f->samples;
  f->hits += hit;
  f->work += work;
}

typedef struct {
  uint64_t calls, hits, work;
  uint64_t batches, batched_calls, unpaid;
  forecast_series model;
} forecast_history;

/* Read cumulative counters once. A batch of calls cannot identify the
 * outcome and cost of the last call. Advance the baseline even then. */
static inline int forecast_calls(forecast_history *h, uint64_t calls, uint64_t hits,
                                 uint64_t work, int train) {
  if (h->calls == calls && h->hits == hits && h->work == work) return 0;
  if (train && calls > h->calls) {
    const uint64_t count = calls - h->calls;
    if (count > 1) {
      ++h->batches;
      h->batched_calls += count;
    } else if (work <= h->work) {
      ++h->unpaid;
    } else {
      forecast_update(&h->model, work - h->work, hits != h->hits);
    }
  }
  h->calls = calls;
  h->hits = hits;
  h->work = work;
  return 1;
}

typedef struct {
  forecast_history arms[TACTIX_SCHED_COUNT], rules[TACTIX_PLAN_RULES];
  forecast_series search[2];
  tactix_schedule_progress previous;
  uint64_t roots, reviews, active;
} forecasts;

static inline int forecast_review(void *state, const tactix_observation *o,
                                  tactix_plan *next) {
  forecasts *f = (forecasts *)state;
  const tactix_schedule *s = o->history;
  if (!next) return 1; /* Censored, including a normal terminal observation. */
  if (!s->reviews) memset(f, 0, sizeof *f);
  ++f->reviews;
  const int train = s->reviews > 1; /* First interval includes startup. */
  int activity = 0;
  for (int i = 1; i < TACTIX_SCHED_COUNT; ++i) {
    const tactix_schedule_account *a = &s->accounts[i];
    activity |= forecast_calls(&f->arms[i], a->calls, a->publications, a->cost, train);
  }
  if (activity) ++f->active;
  /* Recurring rules run inside an arm. Always baseline startup too. */
  if (activity || !train) {
    for (int i = 0; i < TACTIX_PLAN_RULES; ++i) {
      const tactix_rule_history *r = &s->rules[i];
      forecast_calls(&f->rules[i], r->runs, r->effects, r->work, train);
    }
  } else if (o->search.switches == f->previous.switches) {
    forecast_update(&f->search[!!o->search.stable],
                    o->search.ticks - f->previous.ticks, o->roots > f->roots);
  }
  f->previous = o->search;
  f->roots = o->roots;
  return 1;
}
#endif
