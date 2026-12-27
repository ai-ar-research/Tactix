#include "policies/reasoning.hpp"

#include "rules/registry.hpp"
#include "strategy/lucky_execution.hpp"

#include <algorithm>
#include <bit>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

using Wide = unsigned __int128;
constexpr unsigned whole = 1000;
constexpr const char *names[] = {"CDCL", "Walk", "Rephase", "Probe", "Eliminate",
                                 "Affine", "Graph", "FX", "Factor", "ConflictER", "AffineStep",
                                 "Structure", "Lucky", "AffineRoot", "FastEliminate", "Program"};
static_assert(std::size(names) == TACTIX_SCHED_COUNT);
static_assert(TACTIX_SCHED_COUNT < 32 && TACTIX_PLAN_RULES <= 64);
static_assert(tactix::LUCKY_INSTANCE_COUNT <= TACTIX_PLAN_CASCADE);

bool atomic_service(tactix_schedule_arm arm) {
  return arm == TACTIX_SCHED_ER || arm == TACTIX_SCHED_FX || arm == TACTIX_SCHED_AFFINE_STEP;
}

// A fixed opt-out of a frequent service is sampled. Keep every
// adaptive decline and the exact terminal counts.
bool trace_call(tactix_schedule_arm arm, uint64_t n) {
  return arm != TACTIX_SCHED_AFFINE_STEP || !(n & (n - 1));
}

uint64_t clamp(Wide n) { return std::min<Wide>(n, UINT64_MAX); }
uint64_t add(uint64_t a, uint64_t b) { return clamp(Wide{a} + b); }
uint64_t delta(uint64_t end, uint64_t start) { return end >= start ? end - start : 0; }
uint64_t scaled(uint64_t x, unsigned share) { return Wide{x} * share / whole; }

} // namespace

namespace tactix {

tactix_observation plan_observation(const Kernel &k) {
  tactix_observation o{};
  o.search = search_progress(k);
  o.decisions = k.stats.decisions;
  o.propagations = k.stats.propagations;
  o.roots = k.stats.root_assignments;
  o.variables = k.nvars;
  o.clauses = k.watches.binary_clauses() + k.live_irredundant_large;
  if (!k.inconsistent) {
    const auto &rules = tactix_rules();
    assert(rules.size() <= TACTIX_PLAN_RULES);
    for (size_t i = 0; i < rules.size() && i < TACTIX_PLAN_RULES; ++i)
      if (rule_guard(rules[i], k)) o.applicable |= UINT64_C(1) << i;
    if (lucky_guard(k)) {
      for (unsigned id = 0; id < LUCKY_INSTANCE_COUNT; ++id)
        if (execution::lucky_instance_admissible(k, id)) o.lucky |= TACTIX_OFFER(id);
      o.lucky |= TACTIX_OFFER(TACTIX_PLAN_CASCADE);
    }
  }
  return o;
}

tactix_graph_slice graph_slice_state(const Kernel &k) {
  const auto &session = k.graph_labeling_session;
  const uint64_t window = session.recommended_continuation_work();
  uint64_t limit = window ? window : session.slice_limit();
  if (kernel_has_work_budget(k)) limit = std::min(limit, k.work_budget);
  return {limit, session.window_work(), window != 0};
}

// Nonnegative fits on the neutral December four-suite traces. Coefficients
// are millionths of a search tick. Price deltas of cumulative counters, so
// the planner never reads a timer or a proof-dependent cost.
tactix_schedule_sample reasoning_sample(const Kernel &k, tactix_schedule_arm arm) {
  const auto &s = k.stats;
  tactix_schedule_sample x{};
  if (static_cast<unsigned>(arm) >= TACTIX_SCHED_COUNT) return x;
  x.search = search_progress(k);
  x.edits = k.touch_epoch;
  x.roots = s.root_assignments;
  const Wide arena = k.arena.size(), variables = k.nvars;
  Wide variable = 0, setup = 0;
  // Grants and continuations use logical work. Price only the scans executed.
  const auto actual = add(delta(s.factor_ticks, s.factor_skipped_ticks), s.factor_preview_ticks);
  const Wide factor = 273070 * Wide{actual} + 18242931 * Wide{s.factor_large_remainders};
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
  case TACTIX_SCHED_PROGRAM:
  case TACTIX_SCHED_LUCKY:
    // These are raw kernel ticks. Some recognizers have only local meters.
    x.work = s.ticks;
    x.results = s.lucky_probes;
    break;
  case TACTIX_SCHED_FAST_ELIMINATE:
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
    x.work = actual;
    x.results = s.factorings;
    variable = factor;
    break;
  case TACTIX_SCHED_FX:
    x.available = k.factor_selection && k.factor_selection->fx_allowed &&
                  (k.factor_fx || fx_probe_open(k, *k.factor_selection));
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
  case TACTIX_SCHED_AFFINE_ROOT:
  case TACTIX_SCHED_AFFINE_STEP:
  case TACTIX_SCHED_AFFINE:
    x.work = s.affine_matrix_init_snapshot_work + s.affine_matrix_init_recognition_work +
        s.affine_matrix_init_matrix_work + s.affine_matrix_init_premise_retention_work +
        s.affine_matrix_init_root_unit_work + s.affine_matrix_service_trail_capture_work +
        s.affine_matrix_service_sync_work + s.affine_matrix_service_session_work +
        s.affine_matrix_service_planner_work + s.affine_matrix_service_revalidation_work +
        s.affine_matrix_service_lifecycle_work;
    x.results = s.affine_matrix_service_applied;
    if (arm == TACTIX_SCHED_AFFINE) setup = 49550 * arena;
    variable = 31040 * Wide{x.work} + 331203 * Wide{s.ticks};
    break;
  case TACTIX_SCHED_STRUCTURE:
    // Discovery work is supplied by the shared allowance at stage completion.
    x.results = s.sr_applied;
    variable = 331203 * Wide{s.ticks};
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

void tactix_schedule_record_lucky(tactix_schedule *s, unsigned id, tactix_schedule_sample before,
                                  tactix_schedule_sample after, int verdict) {
  if (id >= 32) return;
  const auto work = delta(after.work, before.work);
  auto &a = s->accounts[TACTIX_SCHED_LUCKY];
  ++a.calls;
  a.work = add(a.work, work);
  a.publications += verdict == 10 || verdict == 20 || after.roots != before.roots;
  s->lucky_ticks[id] = add(s->lucky_ticks[id], work);
}

uint64_t tactix_schedule_interval(tactix_schedule_curve c, uint64_t rounds, int probe) {
  // Preserve both truncations of kimits.h UPDATE_CONFLICT_LIMIT and
  // both additions of kissat_scale_delta, including on the first run.
  const double n = static_cast<double>(rounds ? rounds : 1);
  const double lg = std::log10(n + c.offset);
  const auto ticks = [](double v) -> uint64_t {
    if (!(v >= 0 && v < 0x1p64)) return UINT64_MAX;
    return static_cast<uint64_t>(v);
  };
  const auto base = ticks(probe ? c.probe * n * lg : c.eliminate * n * lg * lg);
  const double f = std::log10(static_cast<double>(c.clauses) + 1.0 + c.offset) - c.shift;
  return ticks((c.quadratic * f * f + c.constant) * static_cast<double>(base));
}

void tactix_schedule_advance(tactix_schedule_service *s, tactix_schedule_curve c, uint64_t conflicts) {
  s->next_conflicts = add(conflicts, tactix_schedule_interval(c, ++s->occurrences, false));
}

void tactix_schedule_judge(tactix_schedule_service *s, int fruitful) {
  auto &delay = s->delay_current;
  if (fruitful) delay /= 2;
  else delay = !delay ? 1 : delay > UINT32_MAX / 2 ? UINT32_MAX : 2 * delay;
  s->delay_count = delay;
}

uint64_t tactix_schedule_renew(const tactix_schedule *s, uint64_t hard, uint64_t window,
    uint64_t granted, uint64_t consumed, uint64_t units, int effective, int required) {
  const auto progress = add(units, !!effective + !!required);
  if (!window || !progress || granted >= hard) return granted;
  const auto renewed = std::min(hard, add(std::max(granted, consumed), clamp(Wide{window} * progress)));
  if (s->trace)
    std::fprintf(stderr, "[schedule] renew arm=Structure consumed=%" PRIu64
        " progress=%" PRIu64 " previous=%" PRIu64 " grant=%" PRIu64 "\n",
        consumed, progress, granted, renewed);
  return renewed;
}

void tactix_schedule_resume(tactix_schedule *s, tactix_schedule_progress p, uint64_t keep) {
  if (!tactix_schedule_observing(s)) return;
  auto &count = keep ? s->partial_restarts : s->full_restarts;
  ++count;
  // Bound the transcript on restart-intensive searches. Exact totals are
  // in the footer, including restarts that had no optional work to offer.
  if (s->trace && !(count & (count - 1)))
    std::fprintf(stderr, "[schedule] restart conflicts=%" PRIu64 " ticks=%" PRIu64
        " retained=%" PRIu64 " occurrence=%" PRIu64 "\n", p.conflicts, p.ticks, keep, count);
}

void tactix_schedule_report(const tactix_schedule *s) {
  if (!tactix_schedule_observing(s)) return;
  std::printf("c schedule restarts full=%" PRIu64 " partial=%" PRIu64 "\n",
              s->full_restarts, s->partial_restarts);
  std::printf("c plans reviews=%" PRIu64 " proposals=%" PRIu64 " applied=%" PRIu64
              " passed=%" PRIu64 " max_lag=%" PRIu64 " pending=%d\n",
              s->reviews, s->proposals, s->applied, s->passed, s->max_lag, std::popcount(s->ready));
  for (unsigned i = 1; i < TACTIX_SCHED_COUNT; ++i) {
    const auto &a = s->accounts[i];
    if (a.declined)
      std::printf("c plan-declines %s count=%" PRIu64 "\n", names[i], a.declined);
    if (a.calls || a.skipped)
      std::printf("c schedule %s runs=%" PRIu64 " work=%" PRIu64 " cost=%" PRIu64
          " adjusted=%" PRIu64 " skipped=%" PRIu64 " restored=%d\n", names[i], a.calls,
          a.work, a.cost, a.adjusted, a.skipped, a.blocked);
  }
}

void tactix_schedule_start_search(tactix_schedule *s, tactix_schedule_progress p) {
  s->startup = false;
  if (!tactix_schedule_observing(s)) return;
  s->started = true;
  s->start = p;
  for (auto &a : s->accounts) {
    a.last_tick = p.ticks;
    a.last_conflict = p.conflicts;
  }
}

void tactix_schedule_begin_phase(tactix_schedule *s, tactix_schedule_arm arm, tactix_schedule_progress p) {
  if (!tactix_schedule_observing(s)) return;
  tactix_schedule_settle(s, p);
  s->phase = arm;
  s->phase_start = p;
}

// Settle only at boundaries. Several publications without intervening CDCL
// share an interval. Never assign that interval to the last one alone.
void tactix_schedule_settle(tactix_schedule *s, tactix_schedule_progress p) {
  if (!tactix_schedule_observing(s) || s->startup || s->phase) return;
  const auto old = s->start;
  if (s->started && old.switches == p.switches && p.conflicts == old.conflicts) {
    if (!p.conflicts) s->start = p;
    return;
  }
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
      // Faster search protects the entire bundle. Attribute loss to an
      // isolated trial only, never to a coincident publication.
      a.later_conflicts = n;
      a.later_ticks = ticks;
      a.later_expected = expected;
      a.bundle = bundle;
      if (expected && ticks < expected) {
        a.idle = a.credit = a.saving = 0;
        if (atomic_service(static_cast<tactix_schedule_arm>(i))) a.share = whole;
        s->ready &= ~TACTIX_OFFER(i);
      }
      if (isolated && expected && a.trial && delta(ticks, expected) > a.saving)
        a.blocked = true;
      if (a.saving && a.runs && !a.trial && !a.blocked && s->adaptive && expected &&
          a.share == whole && !(s->ready & TACTIX_OFFER(i))) {
        // An observation can request a review, never install a plan.
        if (!s->ready) s->since = p.ticks;
        // Freeze the evidence. The same service may run again before
        // review. A new miss cannot erase an earlier priced interval.
        ++s->proposals;
        s->ready |= TACTIX_OFFER(i);
        a.proposed_cost = std::min(a.observed_cost / a.runs, a.saving);
        a.proposed_search = a.observed_search / a.runs;
      }
      if (s->trace && trace_call(static_cast<tactix_schedule_arm>(i), a.calls))
        std::fprintf(stderr, "[schedule] feedback arm=%s conflicts=%" PRIu64
            " interval=%" PRIu64 " ticks=%" PRIu64 " expected=%" PRIu64
            " isolated=%d share=%u blocked=%d\n", names[i], p.conflicts, n,
            ticks, expected, isolated, a.share, a.blocked);
    }
    work = add(work, ticks);
    count = add(count, n);
  }
  if (s->started && old.switches != p.switches)
    for (unsigned i = 1; i < TACTIX_SCHED_COUNT; ++i)
      if (s->pending & TACTIX_OFFER(i)) s->accounts[i].bundle = 0;
  if (s->trace && s->started && old.switches != p.switches)
    std::fprintf(stderr, "[schedule] mode stable=%d conflicts=%" PRIu64 " ticks=%" PRIu64 "\n",
                 p.stable, p.conflicts, p.ticks);
  s->pending = s->withheld = 0;
  s->started = true;
  s->start = p;
}

int tactix_schedule_checkpoint(tactix_schedule *s, tactix_schedule_progress p) {
  if (p.level) return 0;
  if (s->pending && p.ticks >= s->next_review &&
      delta(p.ticks, s->start.ticks) >= s->minimum) tactix_schedule_settle(s, p);
  return tactix_schedule_due_review(s, p.conflicts, p.ticks);
}

tactix_schedule_arm tactix_schedule_take(const tactix_schedule *s, unsigned *remaining) {
  *remaining &= TACTIX_OFFER(TACTIX_SCHED_COUNT) - 2;
  if (!*remaining) return TACTIX_SCHED_SEARCH;
  unsigned i = std::countr_zero(*remaining);
  if (s->external)
    for (unsigned rest = *remaining & (*remaining - 1); rest; rest &= rest - 1) {
      const unsigned j = std::countr_zero(rest);
      if (s->plan.arm[j].priority > s->plan.arm[i].priority) i = j;
    }
  *remaining &= ~TACTIX_OFFER(i);
  return static_cast<tactix_schedule_arm>(i);
}

tactix_schedule_arm tactix_schedule_select(tactix_schedule *s, unsigned offers,
                                           tactix_schedule_progress p) {
  unsigned remaining = offers & (TACTIX_OFFER(TACTIX_SCHED_COUNT) - 2);
  if (!remaining) return TACTIX_SCHED_SEARCH;
  tactix_schedule_settle(s, p);
  while (remaining) {
    const auto arm = tactix_schedule_take(s, &remaining);
    const unsigned i = arm;
    auto &a = s->accounts[i];
    if (a.resume && p.conflicts < a.resume) continue;
    if (tactix_schedule_observing(s)) ++a.offers;
    const bool declined = !tactix_schedule_allows(s, arm, p.conflicts);
    bool wait = declined;
    if (!wait && s->adaptive && a.share && a.share < whole && !a.blocked) {
      if (arm == TACTIX_SCHED_PROBE || arm == TACTIX_SCHED_ELIMINATE) {
        // A pass above the root also supplies a restart. A zero-output
        // pass tells us nothing about the value of dropping the trail.
        // Only release time at a natural root. Keep a live deadline fixed.
        if (!a.resume && !p.level) {
          const auto gap = scaled(delta(p.conflicts, a.last_conflict), whole - a.share);
          if (gap) a.resume = add(p.conflicts, gap);
        }
        wait = p.conflicts < a.resume;
      } else if (atomic_service(arm)) {
        // Atomic work can only be deferred as a whole.
        a.credit = add(a.credit, a.saving);
        if (a.price && a.credit >= a.price) {
          a.credit = 0;
          a.share = whole;
          a.trial = true;
          a.saving = a.price;
          a.idle = 0;
          s->withheld |= TACTIX_OFFER(i);
          s->pending |= TACTIX_OFFER(i);
          wait = true;
        }
      }
    }
    if (declined) ++a.declined;
    else if (wait) ++a.skipped;
    if (s->trace && ((wait && !declined) || trace_call(arm, a.offers)))
      std::fprintf(stderr, "[schedule] %s arm=%s offers=%x conflicts=%" PRIu64
          " ticks=%" PRIu64 " level=%u resume=%" PRIu64 "\n",
          wait ? "decline" : "timeline", names[i], offers, p.conflicts, p.ticks, p.level, a.resume);
    if (!wait) {
      s->plan.request &= ~TACTIX_OFFER(i);
      return arm;
    }
    if (s->trace && !remaining && trace_call(arm, a.offers))
      std::fprintf(stderr, "[schedule] resume arm=CDCL conflicts=%" PRIu64 " ticks=%" PRIu64 "\n",
                   p.conflicts, p.ticks);
  }
  return TACTIX_SCHED_SEARCH;
}

tactix_schedule_choice tactix_schedule_budget(tactix_schedule *s, tactix_schedule_arm arm,
                                              uint64_t native, uint64_t conflicts) {
  if (arm == TACTIX_SCHED_SEARCH || static_cast<unsigned>(arm) >= TACTIX_SCHED_COUNT)
    return {TACTIX_SCHED_SEARCH, 0, 0};
  const auto &a = s->accounts[arm];
  const int cap = s->plan.arm[arm].effort;
  unsigned share = s->adaptive && a.share && !a.blocked && !a.resume ? a.share : whole;
  if (cap > 0) share = std::min(share, static_cast<unsigned>(cap));
  const uint64_t grant = native ? std::max<uint64_t>(1, scaled(native, share)) : 0;
  if (s->trace && trace_call(arm, a.calls + 1))
    std::fprintf(stderr, "[schedule] budget arm=%s conflicts=%" PRIu64
        " native=%" PRIu64 " grant=%" PRIu64 "%s\n", names[arm], conflicts, native, grant,
        arm == TACTIX_SCHED_ER && s->adaptive ? " smaller_row=1" : "");
  return {arm, native, grant};
}

int tactix_schedule_graph_next(tactix_schedule *s, tactix_graph_run *run,
                               tactix_graph_slice step, uint64_t conflicts) {
  auto &total = run->total;
  // A shorter slice yields to search. Repeating an unaffordable Window
  // cannot advance it, even if publishing the hint charged more work.
  if (total.grant < total.native ||
      (run->window && step.window && run->cursor == step.cursor)) return 0;
  const auto dose = tactix_schedule_budget(s, TACTIX_SCHED_GRAPH, step.limit, conflicts);
  run->cursor = step.cursor;
  run->window = step.window;
  run->bounded = step.window || dose.grant < dose.native;
  run->grant = dose.grant;
  total.arm = dose.arm;
  total.native = add(total.native, dose.native);
  total.grant = add(total.grant, dose.grant);
  return 1;
}

void tactix_schedule_order(const tactix_schedule *s, tactix_slot_order *slots, unsigned count) {
  // Hold producer/consumer boundaries, the forward pair's single meter
  // and elimination's round termination fixed. Sort only independent runs.
  const auto &rules = tactix::tactix_rules();
  unsigned begin = 0;
  for (unsigned i = 0; i < count; ++i) {
    auto slot = slots[i];
    const unsigned id = slot.rule;
    if (id >= TACTIX_PLAN_RULES || id >= rules.size()) { begin = i + 1; continue; }
    const auto *name = rules[id].name;
    if (!std::strcmp(name, "Congruence") || !std::strcmp(name, "Substitute") ||
        !std::strcmp(name, "Sweep") || !std::strcmp(name, "Strengthen") ||
        !std::strcmp(name, "SubsumeForward") || !std::strcmp(name, "BVE")) {
      begin = i + 1;
      continue;
    }
    unsigned j = i;
    const auto rank = s->plan.rule[id].priority;
    while (j > begin && s->plan.rule[slots[j-1].rule].priority < rank) {
      slots[j] = slots[j-1];
      --j;
    }
    slots[j] = slot;
  }
}

uint64_t tactix_schedule_rule(tactix_schedule *s, tactix_schedule_arm phase,
    int id, const char *rule, uint64_t native, uint64_t conflicts, unsigned exhausted) {
  // A smaller reservation on a nonbinding meter saves no work. Never
  // rescale the ramp or apply a parent adjustment to a nested action.
  const bool adjustable = conflicts && exhausted >= 2 && std::strcmp(rule, "BVE") &&
                          std::strcmp(rule, "Factor");
  auto grant = adjustable ? tactix_schedule_budget(s, phase, native, conflicts).grant : native;
  if (s->external && static_cast<unsigned>(id) < TACTIX_PLAN_RULES) {
    const auto cap = s->plan.rule[id].effort;
    const auto parent = s->plan.arm[phase].effort;
    const int factor = !std::strcmp(rule, "Factor") ? s->plan.arm[TACTIX_SCHED_FACTOR].effort : 0;
    for (int limit : {int(cap), int(parent), factor})
      if (limit > 0 && native) grant = std::min(grant, std::max<uint64_t>(1, scaled(native, limit)));
    s->rules[id].granted = add(s->rules[id].granted, grant);
  }
  if (s->trace)
    std::fprintf(stderr, "[schedule] rule-budget rule=%s conflicts=%" PRIu64
        " native=%" PRIu64 " grant=%" PRIu64 "\n", rule, conflicts, native, grant);
  return grant;
}

tactix_schedule_dose tactix_schedule_factor(tactix_schedule *s, tactix_schedule_progress p,
                                           uint64_t remaining, int offer_fx) {
  // An unfinished scan leaves unpopped seeds marked for the next pass.
  // Keep that frontier and the shared FX continuation ceiling intact.
  tactix_schedule_dose dose{{TACTIX_SCHED_FACTOR, remaining, remaining},
                            {TACTIX_SCHED_SEARCH, 0, 0}, s->adaptive && p.conflicts && remaining};
  // An existing FX publication can enable a dose before the first conflict.
  // The owner guards first-witness discovery, including the startup exclusion.
  if ((s->startup || !p.conflicts) && !offer_fx) return dose;
  const auto factor = TACTIX_SCHED_FACTOR, fx = TACTIX_SCHED_FX;
  const auto selected = tactix_schedule_select(s, TACTIX_OFFER(factor) |
      (offer_fx ? TACTIX_OFFER(fx) : 0), p);
  if (selected == fx)
    dose.fx = tactix_schedule_budget(s, fx, 1, p.conflicts);
  if (s->trace)
    std::fprintf(stderr, "[schedule] budget arm=Factor conflicts=%" PRIu64
        " native=%" PRIu64 " grant=%" PRIu64 "%s%s\n", p.conflicts, remaining, remaining,
        offer_fx ? " shared=1" : "", dose.preview ? " preview=1" : "");
  return dose;
}

void tactix_schedule_slot(tactix_schedule *s, int id, const char *rule, uint64_t conflicts,
                          uint64_t start, uint64_t meter, uint64_t limit, int admitted,
                          int effective, unsigned *exhausted) {
  if (s->external && static_cast<unsigned>(id) < TACTIX_PLAN_RULES) {
    auto &r = s->rules[id];
    r.runs += !!admitted;
    r.work = add(r.work, delta(meter, start));
    r.effects += !!effective;
  }
  if (exhausted && admitted && conflicts)
    *exhausted = limit && meter >= limit ? std::min(*exhausted, 1u) + 1 : 0;
  if (s->trace)
    std::fprintf(stderr, "[schedule] %s rule=%s conflicts=%" PRIu64 " meter=%" PRIu64
        " limit=%" PRIu64 "\n", admitted ? "timeline" : "decline", rule, conflicts, meter, limit);
}

void tactix_schedule_complete(tactix_schedule *s, tactix_schedule_choice choice,
                              tactix_schedule_sample before, tactix_schedule_sample after) {
  if (!tactix_schedule_observing(s) || choice.arm == TACTIX_SCHED_SEARCH ||
      static_cast<unsigned>(choice.arm) >= TACTIX_SCHED_COUNT) return;
  const auto arm = choice.arm;
  if (arm == TACTIX_SCHED_FX && before.work == after.work && before.results == after.results)
    return; // No FX discovery or publication in this ordinary dose.
  // Only the enclosing pass advances the accounting clock. A nested
  // result still joins the same bundle and retains its own work meter.
  if (s->phase == arm) s->phase = TACTIX_SCHED_SEARCH;
  else if (s->phase) before.search = after.search = s->phase_start;
  tactix_schedule_settle(s, before.search);
  const auto p = after.search;
  const uint64_t units = delta(after.work, before.work);
  uint64_t cost = add(before.setup, delta(after.cost, before.cost));
  if (arm == TACTIX_SCHED_ER) {
    const uint64_t scan = std::min(units, before.setup);
    cost = clamp((26072 * Wide{scan} + 355291 * Wide{units - scan}) / 1000000);
  }
  const bool changed = after.results != before.results || (arm != TACTIX_SCHED_FX &&
      (after.edits != before.edits || after.roots != before.roots));
  const bool reclaimable = arm != TACTIX_SCHED_FACTOR && arm != TACTIX_SCHED_REPHASE &&
      arm != TACTIX_SCHED_PROGRAM && arm != TACTIX_SCHED_STRUCTURE &&
      (arm != TACTIX_SCHED_WALK || (choice.native && units >= choice.native));
  auto &a = s->accounts[arm];
  a.last_native = choice.native;
  a.last_grant = choice.grant;
  // Keep startup history visible without mixing its one-off costs into
  // recurring rates when the observer is attached.
  if (s->startup || arm == TACTIX_SCHED_FAST_ELIMINATE || arm == TACTIX_SCHED_AFFINE_ROOT) {
    ++a.calls;
    a.adjusted += choice.native != choice.grant;
    a.publications += changed;
    a.work = add(a.work, units);
    a.cost = add(a.cost, cost);
    return;
  }
  // Fixpoint rounds with no intervening search share one observation.
  // An empty tail cannot erase a publication or establish a second miss.
  const bool first = !(s->pending & TACTIX_OFFER(arm));
  const bool adjusted = choice.native != choice.grant || a.resume;
  const bool returned = s->withheld & TACTIX_OFFER(arm);
  s->withheld &= ~TACTIX_OFFER(arm);
  if (s->ready & TACTIX_OFFER(arm)) ++s->passed;
  a.trial = adjusted || (!first && !returned && a.trial);
  if (changed || a.trial || !reclaimable) s->ready &= ~TACTIX_OFFER(arm);
  a.bundle = 0;
  ++a.calls;
  a.publications += changed;
  a.adjusted += adjusted;
  a.work = add(a.work, units);
  a.cost = add(a.cost, cost);
  if (!a.trial) {
    ++a.runs;
    a.observed_cost = add(a.observed_cost, cost);
    a.observed_search = add(a.observed_search, delta(before.search.ticks, a.last_tick));
    const uint64_t idle = changed || !reclaimable ? 0 : cost;
    if (!atomic_service(arm) || a.share == whole || !a.share || changed)
      a.saving = std::min(first ? a.idle : a.saving, idle);
    a.idle = first ? idle : std::min(a.idle, idle);
  } else a.idle = 0;
  // A sub-tick sample cannot price an indivisible future call or
  // invalidate credit earned against its last measurable cost.
  if (cost) a.price = cost;
  if (!a.share || changed || a.trial || !atomic_service(arm)) {
    a.share = whole;
    a.credit = 0;
  }
  if (!a.trial) a.last_tick = p.ticks;
  else a.last_tick = add(a.last_tick, delta(p.ticks, before.search.ticks));
  a.last_conflict = p.conflicts;
  a.resume = 0;
  s->pending |= TACTIX_OFFER(arm);
  if (!s->started) s->start = p;
  else if (!s->phase) {
    s->start.ticks = add(s->start.ticks, delta(p.ticks, before.search.ticks));
    s->start.conflicts = add(s->start.conflicts, delta(p.conflicts, before.search.conflicts));
  }
  s->started = true;
  if (s->trace && trace_call(arm, a.calls))
    std::fprintf(stderr, "[schedule] result arm=%s conflicts=%" PRIu64
        " cost=%" PRIu64 " work=%" PRIu64 " changed=%d adjusted=%d\n",
        names[arm], p.conflicts, cost, units, changed, adjusted);
}
