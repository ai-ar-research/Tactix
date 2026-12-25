#include "tactix_schedule.h"
#include "tactix.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>

namespace {
using Wide = unsigned __int128;

bool valid(const tactix_plan &plan) {
  constexpr unsigned phases = TACTIX_OFFER(TACTIX_SCHED_REPHASE) |
      TACTIX_OFFER(TACTIX_SCHED_PROBE) | TACTIX_OFFER(TACTIX_SCHED_ELIMINATE);
  if (plan.request & ~phases) return false;
  const auto valid_share = [](int n) { return n >= -1 && n <= 1000; };
  for (auto d : plan.arm) if (!valid_share(d.effort)) return false;
  for (auto d : plan.rule) if (!valid_share(d.effort)) return false;
  return plan.search.branch <= TACTIX_BRANCH_EVSIDS &&
         plan.search.restart <= TACTIX_RESTART_RELUCTANT &&
         plan.search.phase <= TACTIX_PHASE_ROTATE;
}

// Reserve search / (search + wasted work) of the native allowance.
// Estimate both in search ticks from completed native grants only.
bool reserve(tactix_schedule_account &a) {
  if (a.blocked || a.trial) return false;
  const uint64_t waste = a.proposed_cost, search = a.proposed_search;
  if (!waste || !search) return false;
  const unsigned release = 1000 * Wide{waste} / (Wide{search} + waste);
  a.saving = Wide{waste} * release / 1000;
  a.share = a.saving ? 1000 - release : 1000;
  return a.saving != 0;
}
} // namespace

int tactix_schedule_review(tactix_schedule *s, const tactix_planner *policy,
                           tactix_observation o) {
  const auto p = o.search;
  if (p.level || (s->reviews && !tactix_schedule_due_review(s, p.conflicts, p.ticks))) return 0;
  if (policy) {
    o.history = s;
    auto next = s->plan;
    if (!policy->choose || !policy->choose(policy->state, &o, &next) || !valid(next) ||
        next.program > policy->count || (next.program && !policy->menu)) return -1;
    s->plan = next;
    s->external = true;
  }
  ++s->reviews;
  const auto span = s->plan.review_ticks ? s->plan.review_ticks : s->minimum;
  s->next_review = p.ticks + std::min(UINT64_MAX - p.ticks, span);
  s->last_review = p.conflicts;
  const auto lag = s->ready && p.ticks >= s->since ? p.ticks - s->since : 0;
  s->max_lag = std::max(s->max_lag, lag);
  for (unsigned i = 1; i < TACTIX_SCHED_COUNT; ++i)
    if (s->ready & TACTIX_OFFER(i)) s->applied += reserve(s->accounts[i]);
  if (s->trace)
    std::fprintf(stderr, "[schedule] plan id=%" PRIu64 " conflicts=%" PRIu64
        " ticks=%" PRIu64 " next=%" PRIu64 " ready=%x lag=%" PRIu64
        " branch=%u restart=%u phase=%u\n", s->reviews, p.conflicts, p.ticks, s->next_review,
        s->ready, lag,
        s->plan.search.branch, s->plan.search.restart, s->plan.search.phase);
  s->ready = 0;
  return 1;
}

uint32_t tactix_schedule_window(tactix_startup_settings c, tactix_startup_window window) {
  if (window == TACTIX_DIRECT_CSP) return c.onehot ? TACTIX_OFFER(TACTIX_LUCKY_DIRECT_CSP_MODEL) : 0;
  if (window == TACTIX_ONEHOT) return c.onehot ? TACTIX_OFFER(TACTIX_LUCKY_ONEHOT_MODEL) : 0;
  if (window == TACTIX_ORIGINAL) return
      (c.ramsey ? TACTIX_OFFER(TACTIX_LUCKY_STARTUP_RAMSEY) : 0) |
      TACTIX_OFFER(TACTIX_LUCKY_STARTUP_PARITY) |
      (c.count && c.matching ? TACTIX_OFFER(TACTIX_LUCKY_STARTUP_MATCHING_COUNT) : 0) |
      (c.count && c.quotient ? TACTIX_OFFER(TACTIX_LUCKY_STARTUP_AFFINE_QUOTIENT) : 0) |
      (c.count ? TACTIX_OFFER(TACTIX_LUCKY_STARTUP_COUNT) : 0);
  return
      (c.signed_cardinality ? TACTIX_OFFER(TACTIX_LUCKY_SIGNED_CARDINALITY_PROOF) : 0) |
      (c.exact_cover ? TACTIX_OFFER(TACTIX_LUCKY_EXACT_COVER_MODEL) : 0) |
      (c.independent_set ? TACTIX_OFFER(TACTIX_LUCKY_INDEPENDENT_SET_MODEL) : 0) |
      (c.stconn ? TACTIX_OFFER(TACTIX_LUCKY_STCONN_PROOF) : 0) |
      (c.balanced_signature ? TACTIX_OFFER(TACTIX_LUCKY_BALANCED_SIGNATURE_MODEL) : 0) |
      (c.fermat ? TACTIX_OFFER(TACTIX_LUCKY_FERMAT_MODEL) : 0) |
      (c.cerny ? TACTIX_OFFER(TACTIX_LUCKY_CERNY_MODEL) : 0) |
      (c.lookup ? TACTIX_OFFER(TACTIX_LUCKY_LOOKUP_CIRCUIT_MODEL) : 0) |
      (c.simon ? TACTIX_OFFER(TACTIX_LUCKY_SIMON_MODEL) : 0) |
      TACTIX_OFFER(TACTIX_LUCKY_PARITY_PROOF) |
      (c.parity ? TACTIX_OFFER(TACTIX_LUCKY_PARITY_MODEL) : 0) |
      TACTIX_OFFER(TACTIX_LUCKY_EXACT_ONE_PROOF);
}

const tactix_startup_action *tactix_schedule_owner(const tactix_schedule *s, uint32_t *remaining) {
  static constexpr tactix_startup_action owners[] = {
    {TACTIX_LUCKY_STARTUP_RAMSEY, 20, "startup-ramsey-dsr", nullptr, nullptr},
    {TACTIX_LUCKY_STARTUP_PARITY, 20, "startup-parity-pb", nullptr, nullptr},
    {TACTIX_LUCKY_STARTUP_MATCHING_COUNT, 20, "startup-matching-count-pb", nullptr, nullptr},
    {TACTIX_LUCKY_STARTUP_AFFINE_QUOTIENT, 0, "startup-affine-quotient", nullptr, nullptr},
    {TACTIX_LUCKY_STARTUP_COUNT, 20, "startup-count-pb", nullptr, nullptr},
    {TACTIX_LUCKY_SIGNED_CARDINALITY_PROOF, 20, "signed-cardinality-proof",
     "signed_cardinality_proof_begin", "signed_cardinality_proof_end"},
    {TACTIX_LUCKY_EXACT_COVER_MODEL, 10, "exact-cover-model", nullptr, nullptr},
    {TACTIX_LUCKY_INDEPENDENT_SET_MODEL, 10, "independent-set-model", nullptr, nullptr},
    {TACTIX_LUCKY_STCONN_PROOF, 20, "stconn-proof",
     "stconn_proof_begin", "stconn_proof_end"},
    {TACTIX_LUCKY_BALANCED_SIGNATURE_MODEL, 10, "balanced-signature-model",
     "balanced_signature_model_begin", "balanced_signature_model_end"},
    {TACTIX_LUCKY_FERMAT_MODEL, 10, "fermat-model",
     "fermat_model_begin", "fermat_model_end"},
    {TACTIX_LUCKY_CERNY_MODEL, 10, "cerny-model",
     "cerny_model_begin", "cerny_model_end"},
    {TACTIX_LUCKY_LOOKUP_CIRCUIT_MODEL, 10, "lookup-circuit-model",
     "lookup_circuit_model_begin", "lookup_circuit_model_end"},
    {TACTIX_LUCKY_SIMON_MODEL, 10, "simon-model",
     "simon_model_begin", "simon_model_end"},
    {TACTIX_LUCKY_PARITY_PROOF, 20, "parity-proof",
     "parity_proof_begin", "parity_proof_end"},
    {TACTIX_LUCKY_PARITY_MODEL, 10, "parity-model",
     "parity_model_begin", "parity_model_end"},
    {TACTIX_LUCKY_EXACT_ONE_PROOF, 20, "native-exact-one-refutation-opportunity",
     "exact_one_refutation_begin", "exact_one_refutation_end"},
    {TACTIX_LUCKY_DIRECT_CSP_MODEL, 10, "direct-csp-model", "direct_csp_model_begin", "direct_csp_model_end"},
    {TACTIX_LUCKY_ONEHOT_MODEL, 10, "onehot-model", "onehot_model_begin", "onehot_model_end"},
  };
  const tactix_startup_action *best = nullptr;
  const auto &rank = s->plan.lucky_priority;
  for (const auto &a : owners) {
    if (!(*remaining & TACTIX_OFFER(a.instance))) continue;
    if (!best || rank[a.instance] > rank[best->instance]) best = &a;
    if (!s->external) break;
  }
  if (best) *remaining &= ~TACTIX_OFFER(best->instance);
  return best;
}

int tactix_schedule_lucky(tactix_schedule *s, unsigned instance, uint64_t conflicts) {
  if (instance >= 32) return 0;
  const unsigned bit = 1u << instance;
  s->lucky_offers |= bit;
  if ((s->plan.omit_lucky & bit) || !tactix_schedule_allows(s, TACTIX_SCHED_LUCKY, conflicts))
    return 0;
  s->lucky_runs |= bit;
  return 1;
}

int tactix_schedule_admit(tactix_schedule *s, int rule, uint64_t conflicts) {
  if (!s->external || (unsigned)rule >= TACTIX_PLAN_RULES) return 1;
  ++s->rules[rule].offers;
  const auto &d = s->plan.rule[rule];
  return d.effort >= 0 && conflicts >= d.after_conflicts;
}

uint64_t tactix_schedule_next(const tactix_schedule *s, uint64_t rephase, uint64_t probe,
                              uint64_t rounds, uint64_t eliminate) {
  const auto due = [&](tactix_schedule_arm arm, uint64_t deadline) {
    const auto &request = s->plan.arm[arm];
    if (!tactix_schedule_allows(s, arm, UINT64_MAX)) return UINT64_MAX;
    if (s->plan.request & TACTIX_OFFER(arm)) deadline = 0;
    return std::max({deadline, request.after_conflicts, s->accounts[arm].resume});
  };
  const auto d = tactix_schedule_deadlines(rephase, probe, rounds, eliminate);
  return std::min({due(TACTIX_SCHED_REPHASE, d.rephase), due(TACTIX_SCHED_PROBE, d.probe),
                   due(TACTIX_SCHED_ELIMINATE, d.eliminate)});
}
