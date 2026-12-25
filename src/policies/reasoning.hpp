#pragma once

#include "kernel/kernel.hpp"
#include "policies/heuristics.hpp"
#include "strategy/factor_selection.hpp"
#include "tactix_schedule.h"

namespace tactix {

inline tactix_schedule_progress search_progress(const Kernel &k) {
  return {k.stats.conflicts, k.stats.search_ticks, k.stats.switched, k.h && k.h->stable, k.level};
}

tactix_schedule_sample reasoning_sample(const Kernel &, tactix_schedule_arm);
tactix_observation plan_observation(const Kernel &);

inline Lit planned_phase(const Kernel &k, Var v, unsigned phase, int rotation) {
  int sign = 0;
  if (phase == TACTIX_PHASE_TARGET) sign = k.h->target[v];
  if (phase == TACTIX_PHASE_POSITIVE) sign = 1;
  if (phase == TACTIX_PHASE_NEGATIVE) sign = -1;
  if (phase == TACTIX_PHASE_ROTATE) sign = rotation;
  return make_lit(v, (sign ? sign : k.h->saved[v]) < 0);
}

inline bool fx_probe_open(const Kernel &k, const FactorSelection &selection) {
  return k.stats.conflicts && k.stats.factor_ticks && k.fx_probe != Kernel::FxProbe::Closed &&
         (k.fx_probe != Kernel::FxProbe::Exhausted ||
          selection.extension_growth_bound() > k.fx_probe_bound);
}

// An executor reads the grant after preparation (walk warmup, for example,
// can change the reference). A stop can abandon a grant without feedback.
inline tactix_schedule_sample sample_if_enabled(const tactix_schedule &s, const Kernel &k,
                                                 tactix_schedule_arm arm) {
  return tactix_schedule_observing(&s) ? reasoning_sample(k, arm) : tactix_schedule_sample{};
}

} // namespace tactix
