#include "policies/reasoning.hpp"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

using Wide = unsigned __int128;
constexpr unsigned whole = 1000;
constexpr const char *names[] = {"CDCL", "Walk", "Rephase", "Probe", "Eliminate",
                                 "Affine", "Graph", "FX", "Factor", "ConflictER", "AffineStep",
                                 "Structure"};
static_assert(std::size(names) == TACTIX_SCHED_COUNT);

// A fixpoint may be offered before every decision. Log first and
// power-of-two occurrences, with every decline and the terminal totals.
bool trace_call(tactix_schedule_arm arm, uint64_t n) {
  return arm != TACTIX_SCHED_AFFINE_STEP || !(n & (n - 1));
}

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
  if (static_cast<unsigned>(arm) >= TACTIX_SCHED_COUNT) return x;
  x.search = search_progress(k);
  x.edits = k.touch_epoch;
  x.roots = s.root_assignments;
  const Wide arena = k.arena.size(), variables = k.nvars;
  Wide variable = 0, setup = 0;
  // Grants and continuations use logical work. Price only the scans executed.
  const auto actual = s.factor_ticks - s.factor_skipped_ticks + s.factor_preview_ticks;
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
    x.work = s.sr_validation_ticks;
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
  for (unsigned i = 1; i < TACTIX_SCHED_COUNT; ++i) {
    const auto &a = s->accounts[i];
    if (a.calls || a.skipped)
      std::printf("c schedule %s runs=%" PRIu64 " work=%" PRIu64 " cost=%" PRIu64
          " adjusted=%" PRIu64 " skipped=%" PRIu64 " restored=%d\n", names[i], a.calls,
          a.work, a.cost, a.adjusted, a.skipped, a.blocked);
  }
}

// Settle only at boundaries. Several publications without intervening CDCL
// share an interval. Never assign that interval to the last one alone.
void tactix_schedule_settle(tactix_schedule *s, tactix_schedule_progress p) {
  if (!tactix_schedule_observing(s)) return;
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
      if (expected && ticks < expected) a.idle = a.credit = a.saving = 0;
      if (isolated && expected && a.trial && delta(ticks, expected) > a.saving)
        a.blocked = true;
      if (a.saving && !a.trial && !a.blocked && s->adaptive && expected) {
        // Clamp to the fitted rate observed at native grants. Reserve
        // search / (search + wasted work) of the next native allowance.
        const uint64_t span = a.observed_search;
        const uint64_t rate_cost = a.runs ? a.observed_cost / a.runs : 0;
        const uint64_t waste = std::min(rate_cost, a.saving);
        const uint64_t reference = a.runs ? span / a.runs : 0;
        if (reference && waste) {
          const Wide total = Wide{reference} + waste;
          const auto release = static_cast<unsigned>(whole * Wide{waste} / total);
          a.share = whole - release;
          a.saving = scaled(waste, release);
          if (!a.saving) a.share = whole;
        }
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
  if (s->trace && s->started && old.switches != p.switches)
    std::fprintf(stderr, "[schedule] mode stable=%d conflicts=%" PRIu64 " ticks=%" PRIu64 "\n",
                 p.stable, p.conflicts, p.ticks);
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
    bool wait = false, announce = true;
    if (s->adaptive && a.share && a.share < whole && !a.blocked) {
      if (arm == TACTIX_SCHED_PROBE || arm == TACTIX_SCHED_ELIMINATE) {
        // A pass above the root also supplies a restart. A zero-output
        // pass tells us nothing about the value of dropping the trail.
        // Only release time at a natural root. Keep a live deadline fixed.
        if (!a.resume && !p.level) {
          const auto gap = scaled(delta(p.conflicts, a.last_conflict), whole - a.share);
          if (gap) a.resume = add(p.conflicts, gap);
        } else if (a.resume) announce = p.conflicts >= a.resume;
        wait = p.conflicts < a.resume;
      } else if (arm == TACTIX_SCHED_ER || arm == TACTIX_SCHED_FX ||
                 arm == TACTIX_SCHED_AFFINE_STEP || arm == TACTIX_SCHED_REPHASE) {
        // Atomic work can only be deferred as a whole.
        a.credit = add(a.credit, a.saving);
        if (a.price && a.credit >= a.price) {
          a.credit -= a.price;
          a.share = whole;
          a.trial = true;
          a.idle = 0;
          s->pending |= TACTIX_OFFER(i);
          wait = true;
        }
      }
    }
    if (wait && announce) ++a.skipped;
    if (s->trace && announce && (wait || trace_call(arm, a.calls + 1)))
      std::fprintf(stderr, "[schedule] %s arm=%s offers=%x conflicts=%" PRIu64
          " ticks=%" PRIu64 " level=%u resume=%" PRIu64 "\n",
          wait ? "decline" : "timeline", names[i], offers, p.conflicts, p.ticks, p.level, a.resume);
    if (!wait) return arm;
    if (announce && s->trace && !(offers & ~((TACTIX_OFFER(i) << 1) - 1)))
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
  const unsigned share = s->adaptive && a.share && !a.blocked ? a.share : whole;
  const uint64_t grant = native ? std::max<uint64_t>(1, scaled(native, share)) : 0;
  if (s->trace && trace_call(arm, a.calls + 1))
    std::fprintf(stderr, "[schedule] budget arm=%s conflicts=%" PRIu64
        " native=%" PRIu64 " grant=%" PRIu64 "%s\n", names[arm], conflicts, native, grant,
        arm == TACTIX_SCHED_ER && s->adaptive ? " smaller_row=1" : "");
  return {arm, native, grant};
}

uint64_t tactix_schedule_rule(tactix_schedule *s, tactix_schedule_arm phase,
    const char *rule, uint64_t native, uint64_t conflicts, unsigned exhausted) {
  // A smaller reservation on a nonbinding meter saves no work. Never
  // rescale the ramp or apply a parent adjustment to a nested action.
  const bool adjustable = conflicts && exhausted >= 2 && std::strcmp(rule, "BVE") &&
                          std::strcmp(rule, "Factor");
  const auto grant = adjustable ? tactix_schedule_budget(s, phase, native, conflicts).grant : native;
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
  if (!p.conflicts && !offer_fx) return dose;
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

void tactix_schedule_slot(const tactix_schedule *s, const char *rule, uint64_t conflicts,
                          uint64_t meter, uint64_t limit, int admitted, unsigned *exhausted) {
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
  const auto p = after.search;
  const uint64_t units = delta(after.work, before.work);
  uint64_t cost = add(before.setup, delta(after.cost, before.cost));
  if (arm == TACTIX_SCHED_ER) {
    const uint64_t scan = std::min(units, before.setup);
    cost = clamp((26072 * Wide{scan} + 355291 * Wide{units - scan}) / 1000000);
  }
  const bool changed = after.results != before.results || (arm != TACTIX_SCHED_FX &&
      (after.edits != before.edits || after.roots != before.roots));
  const bool reclaimable = arm != TACTIX_SCHED_FACTOR &&
      (arm != TACTIX_SCHED_WALK || (choice.native && units >= choice.native));
  auto &a = s->accounts[arm];
  // Fixpoint rounds with no intervening search share one observation.
  // An empty tail cannot erase a publication or establish a second miss.
  const bool first = !(s->pending & TACTIX_OFFER(arm));
  const bool adjusted = choice.native != choice.grant || a.resume;
  a.trial = adjusted || (!first && a.trial);
  ++a.calls;
  a.adjusted += adjusted;
  a.work = add(a.work, units);
  a.cost = add(a.cost, cost);
  if (!a.trial) {
    ++a.runs;
    a.observed_cost = add(a.observed_cost, cost);
    a.observed_search = add(a.observed_search, delta(before.search.ticks, a.last_tick));
    const uint64_t idle = changed || !reclaimable ? 0 : cost;
    a.saving = std::min(first ? a.idle : a.saving, idle);
    a.idle = first ? idle : std::min(a.idle, idle);
  } else a.idle = 0;
  a.price = cost;
  if (changed) a.credit = 0;
  a.last_tick = p.ticks;
  a.last_conflict = p.conflicts;
  a.share = whole;
  a.resume = 0;
  s->pending |= TACTIX_OFFER(arm);
  s->start = p;
  s->started = true;
  if (s->trace && trace_call(arm, a.calls))
    std::fprintf(stderr, "[schedule] result arm=%s conflicts=%" PRIu64
        " cost=%" PRIu64 " work=%" PRIu64 " changed=%d adjusted=%d\n",
        names[arm], p.conflicts, cost, units, changed, adjusted);
}
