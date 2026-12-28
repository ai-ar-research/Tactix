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
tactix_observation plan_observation(const Kernel &, const tactix_planner *);
tactix_graph_slice graph_slice_state(const Kernel &);

// An explicit zero sign in a rotation means saved, even in stable mode.
inline ResolvedPhase resolve_phase(unsigned order, int rotation, int native_sign = 0) {
  switch (order) {
  case TACTIX_PHASE_SAVED: return ResolvedPhase::Saved;
  case TACTIX_PHASE_TARGET: return ResolvedPhase::Target;
  case TACTIX_PHASE_POSITIVE: return ResolvedPhase::Positive;
  case TACTIX_PHASE_NEGATIVE: return ResolvedPhase::Negative;
  }
  const int sign = order == TACTIX_PHASE_ROTATE ? rotation : native_sign;
  if (sign) return sign > 0 ? ResolvedPhase::Positive : ResolvedPhase::Negative;
  return order ? ResolvedPhase::Saved : ResolvedPhase::Heuristic;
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
