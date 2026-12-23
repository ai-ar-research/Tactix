#include "policies/reasoning.hpp"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace {

using Wide = unsigned __int128;
constexpr unsigned whole = 1000;
constexpr const char *names[] = {"CDCL", "Rephase", "Walk", "Probe", "Eliminate",
                                 "Affine", "Graph", "Factor", "FX", "ConflictER"};
static_assert(std::size(names) == TACTIX_SCHED_COUNT);

uint64_t clamp(Wide n) { return std::min<Wide>(n, UINT64_MAX); }
uint64_t add(uint64_t a, uint64_t b) { return clamp(Wide{a} + b); }
uint64_t delta(uint64_t end, uint64_t start) { return end >= start ? end - start : 0; }
uint64_t scaled(uint64_t x, unsigned share) { return Wide{x} * share / whole; }

} // namespace

namespace tactix {

// Nonnegative fits on the neutral December four-suite traces. Coefficients
// are millionths of a search tick. Price deltas of cumulative counters, so
// the planner never reads a timer or a proof-dependent cost.
tactix_schedule_sample reasoning_sample(const Kernel &k, tactix_schedule_arm arm) {
  const auto &s = k.stats;
  tactix_schedule_sample x{};
  x.search = search_progress(k);
  x.edits = k.touch_epoch;
  x.roots = s.root_assignments;
  const Wide arena = k.arena.size(), variables = k.nvars;
  Wide variable = 0, setup = 0;
  const Wide factor = 273070 * Wide{s.factor_ticks} + 18242931 * Wide{s.factor_large_remainders};
  switch (arm) {
  case TACTIX_SCHED_PROBE:
    setup = 2543714 * arena;
    variable = 331203 * Wide{s.ticks} + 2575891 * Wide{s.propagations} +
        70411 * Wide{s.vivify_ticks} + 279632 * Wide{s.backbone_ticks} +
        176474 * Wide{s.transitive_ticks} + 741150 * Wide{s.sweep_ticks} +
        1850879 * Wide{s.substitute_ticks} + 39596 * Wide{s.congruence_ticks} +
        4985680 * Wide{s.congruence_y1_ticks} + factor;
    x.work = s.vivify_ticks;
    break;
  case TACTIX_SCHED_ELIMINATE:
    setup = 309289 * arena + 1483371 * variables;
    variable = 4482479 * Wide{s.search_ticks} + 8919618 * Wide{s.bve_resolutions} +
        2531104 * Wide{s.bve_definition_ticks} + 215976 * Wide{s.strengthen_visits} +
        24563648 * Wide{s.strengthen_checked} + 176750 * Wide{s.forward_visits};
    x.work = s.bve_resolutions;
    break;
  case TACTIX_SCHED_WALK:
    setup = 184981 * arena + 17336168 * variables;
    x.work = s.walk_steps;
    x.results = s.walk_improved;
    variable = 34497 * Wide{x.work} + 2353491 * Wide{s.ticks};
    break;
  case TACTIX_SCHED_REPHASE:
    setup = 48943 * variables;
    x.results = s.rephased;
    x.work = s.ticks;
    variable = 48943 * Wide{x.work};
    break;
  case TACTIX_SCHED_FACTOR:
    x.work = s.factor_ticks;
    x.results = s.factorings;
    variable = factor;
    break;
  case TACTIX_SCHED_FX:
    x.work = s.factor_fx_discovery_ticks;
    x.results = s.factor_fx_publications;
    variable = 273070 * Wide{x.work};
    break;
  case TACTIX_SCHED_ER:
    x.work = s.conflict_er_batch_work;
    x.results = s.conflict_er_definitions;
    // Price the scan separately from excess indexing work at completion.
    x.setup = k.arena.size();
    return x;
  case TACTIX_SCHED_AFFINE:
    x.work = s.affine_matrix_init_snapshot_work + s.affine_matrix_init_recognition_work +
        s.affine_matrix_init_matrix_work + s.affine_matrix_init_premise_retention_work +
        s.affine_matrix_init_root_unit_work + s.affine_matrix_service_trail_capture_work +
        s.affine_matrix_service_sync_work + s.affine_matrix_service_session_work +
        s.affine_matrix_service_planner_work + s.affine_matrix_service_revalidation_work +
        s.affine_matrix_service_lifecycle_work;
    x.results = s.affine_matrix_service_applied;
    setup = 49550 * arena;
    variable = 31040 * Wide{x.work} + 331203 * Wide{s.ticks};
    break;
  case TACTIX_SCHED_GRAPH:
    x.work = s.graph_labeling_work;
    x.results = s.graph_labeling_sat;
    variable = 260149 * Wide{x.work};
    break;
  default: break;
  }
  x.cost = clamp(variable / 1000000);
  x.setup = clamp(setup / 1000000);
  return x;
}

} // namespace tactix

// Settle only at boundaries. Several publications without intervening CDCL
// share an interval. Never assign that interval to the last one alone.
void tactix_schedule_settle(tactix_schedule *s, tactix_schedule_progress p) {
  if (!tactix_schedule_observing(s)) return;
  const auto old = s->start;
  if (s->started && old.switches == p.switches && p.conflicts == old.conflicts) return;
  const uint64_t n = delta(p.conflicts, old.conflicts), ticks = delta(p.ticks, old.ticks);
  auto &work = s->ticks[!!old.stable], &count = s->conflicts[!!old.stable];
  if (s->started && n && old.switches == p.switches) {
    const unsigned bundle = s->pending;
    const bool isolated = bundle && !(bundle & (bundle - 1));
    const uint64_t expected = count ? clamp(Wide{work} * n / count) : 0;
    for (unsigned i = 1; i < TACTIX_SCHED_COUNT; ++i) {
      if (!(bundle & TACTIX_OFFER(i))) continue;
      auto &a = s->accounts[i];
      // Compare a trial's forecast saving with additional search work.
      // A protected technique keeps its native grant for this solve.
      if (isolated && expected) {
        if (ticks < expected) a.idle = a.credit = a.saving = 0;
        if (a.trial && delta(ticks, expected) > a.saving) a.blocked = true;
      }
      if (a.saving && !a.trial && !a.blocked && s->adaptive) {
        // Clamp to the fitted rate observed at native grants. Reserve
        // search / (search + wasted work) of the next native allowance.
        const uint64_t span = a.observed_search;
        const uint64_t rate_cost = a.runs ? a.observed_cost / a.runs : 0;
        const uint64_t waste = std::min(rate_cost, a.saving);
        const uint64_t reference = a.runs ? span / a.runs : 0;
        if (reference && waste) {
          a.share = std::max<unsigned>(1, Wide{whole} * reference / (Wide{reference} + waste));
          a.saving = scaled(waste, whole - a.share);
        }
      }
      if (s->trace)
        std::fprintf(stderr, "[schedule] feedback arm=%s conflicts=%" PRIu64
            " interval=%" PRIu64 " ticks=%" PRIu64 " expected=%" PRIu64
            " isolated=%d share=%u blocked=%d\n", names[i], p.conflicts, n,
            ticks, expected, isolated, a.share, a.blocked);
    }
    work = add(work, ticks);
    count = add(count, n);
  }
  s->pending = 0;
  s->started = true;
  s->start = p;
}

tactix_schedule_arm tactix_schedule_select(tactix_schedule *s, unsigned offers,
                                           tactix_schedule_progress p) {
  if (!offers) return TACTIX_SCHED_SEARCH;
  tactix_schedule_settle(s, p);
  for (unsigned i = 1; i < TACTIX_SCHED_COUNT; ++i) {
    if (!(offers & TACTIX_OFFER(i))) continue;
    auto &a = s->accounts[i];
    const auto arm = static_cast<tactix_schedule_arm>(i);
    bool wait = false;
    if (s->adaptive && a.share && a.share < whole && !a.blocked) {
      if (arm == TACTIX_SCHED_PROBE || arm == TACTIX_SCHED_ELIMINATE) {
        // A compound pass has fixed entry costs. Let CDCL recover the
        // released fraction of one interval. Never move a live deadline.
        if (!a.resume)
          a.resume = add(p.conflicts, scaled(delta(p.conflicts, a.last_conflict), whole - a.share));
        wait = p.conflicts < a.resume;
      } else if (arm == TACTIX_SCHED_ER || arm == TACTIX_SCHED_FX) {
        // Atomic work can only be deferred as a whole.
        a.credit = add(a.credit, a.saving);
        if (a.price && a.credit >= a.price) {
          a.credit -= a.price;
          a.share = whole;
          a.saving = 0;
          wait = true;
        }
      }
    }
    if (s->trace)
      std::fprintf(stderr, "[schedule] %s arm=%s offers=%x conflicts=%" PRIu64
          " ticks=%" PRIu64 " resume=%" PRIu64 "\n",
          wait ? "decline" : "timeline", names[i], offers, p.conflicts, p.ticks, a.resume);
    if (!wait) return arm;
  }
  return TACTIX_SCHED_SEARCH;
}

tactix_schedule_choice tactix_schedule_budget(tactix_schedule *s, tactix_schedule_arm arm,
                                              uint64_t native, uint64_t conflicts) {
  const auto &a = s->accounts[arm];
  const unsigned share = s->adaptive && a.share && !a.blocked ? a.share : whole;
  const uint64_t grant = native ? std::max<uint64_t>(1, scaled(native, share)) : 0;
  if (s->trace)
    std::fprintf(stderr, "[schedule] budget arm=%s conflicts=%" PRIu64
        " native=%" PRIu64 " grant=%" PRIu64 "\n", names[arm], conflicts, native, grant);
  return {arm, native, grant};
}

tactix_schedule_choice tactix_schedule_rule(tactix_schedule *s, tactix_schedule_arm phase,
    const char *rule, uint64_t native, uint64_t conflicts) {
  const auto arm = !std::strcmp(rule, "Factor") ? TACTIX_SCHED_FACTOR : phase;
  const auto choice = !conflicts || !std::strcmp(rule, "BVE")
      ? tactix_schedule_choice{arm, native, native}
      : tactix_schedule_budget(s, arm, native, conflicts);
  if (s->trace)
    std::fprintf(stderr, "[schedule] rule-budget rule=%s conflicts=%" PRIu64
        " native=%" PRIu64 " grant=%" PRIu64 "\n", rule, conflicts, native, choice.grant);
  return choice;
}

tactix_schedule_choice tactix_schedule_fx(tactix_schedule *s, tactix_schedule_progress p,
                                         uint64_t remaining, int enabled, int delayed) {
  // Discovery and continuations share the original Factor ceiling. A
  // deferred FX leaves ordinary factoring its entire remaining dose.
  if (enabled && !delayed &&
      tactix_schedule_select(s, TACTIX_OFFER(TACTIX_SCHED_FX), p) == TACTIX_SCHED_FX)
    return tactix_schedule_budget(s, TACTIX_SCHED_FX, remaining, p.conflicts);
  return {TACTIX_SCHED_SEARCH, remaining, remaining};
}

void tactix_schedule_slot(const tactix_schedule *s, const char *rule, uint64_t conflicts,
                          uint64_t meter, uint64_t limit, int admitted) {
  if (s->trace)
    std::fprintf(stderr, "[schedule] %s rule=%s conflicts=%" PRIu64 " meter=%" PRIu64
        " limit=%" PRIu64 "\n", admitted ? "timeline" : "decline", rule, conflicts, meter, limit);
}

void tactix_schedule_complete(tactix_schedule *s, tactix_schedule_choice choice,
                              tactix_schedule_sample before, tactix_schedule_sample after) {
  if (!tactix_schedule_observing(s) || choice.arm == TACTIX_SCHED_SEARCH) return;
  const auto arm = choice.arm;
  if (arm == TACTIX_SCHED_FX && before.work == after.work && before.results == after.results)
    return; // No FX discovery or publication in this ordinary dose.
  const auto p = after.search;
  const uint64_t units = delta(after.work, before.work);
  uint64_t cost = add(before.setup, delta(after.cost, before.cost));
  if (arm == TACTIX_SCHED_ER) {
    const uint64_t scan = std::min(units, before.setup);
    cost = clamp((26072 * Wide{scan} + 355291 * Wide{units - scan}) / 1000000);
  }
  const bool changed = after.edits != before.edits || after.roots != before.roots ||
                       after.results != before.results;
  auto &a = s->accounts[arm];
  const bool delayed = a.resume > 0;
  a.trial = choice.native != choice.grant || delayed;
  if (!a.trial) {
    ++a.runs;
    a.observed_cost = add(a.observed_cost, cost);
    a.observed_search = add(a.observed_search, delta(before.search.ticks, a.last_tick));
    a.saving = changed ? 0 : std::min(a.idle, cost);
  }
  a.price = cost;
  a.idle = changed || a.trial ? 0 : cost;
  if (changed) a.credit = 0;
  a.last_tick = p.ticks;
  a.last_conflict = p.conflicts;
  a.share = whole;
  a.resume = 0;
  s->pending |= TACTIX_OFFER(arm);
  s->start = p;
  s->started = true;
  if (s->trace)
    std::fprintf(stderr, "[schedule] result arm=%s conflicts=%" PRIu64
        " cost=%" PRIu64 " work=%" PRIu64 " changed=%d adjusted=%d\n",
        names[arm], p.conflicts, cost, units, changed, a.trial);
}
