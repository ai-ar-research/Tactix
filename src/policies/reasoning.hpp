#pragma once

#include "kernel/kernel.hpp"
#include "policies/heuristics.hpp"
#include "tactix_schedule.h"

namespace tactix {

inline tactix_schedule_progress search_progress(const Kernel &k) {
  return {k.stats.conflicts, k.stats.search_ticks, k.stats.switched, k.h && k.h->stable};
}

tactix_schedule_sample reasoning_sample(const Kernel &, tactix_schedule_arm);

// An executor reads the grant after preparation (walk warmup, for example,
// can change the reference). A stop can abandon a grant without feedback.
inline tactix_schedule_sample sample_if_enabled(const tactix_schedule &s, const Kernel &k,
                                                 tactix_schedule_arm arm) {
  return tactix_schedule_observing(&s) ? reasoning_sample(k, arm) : tactix_schedule_sample{};
}

} // namespace tactix
