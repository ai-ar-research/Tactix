#include "unit_test.hpp"
#include "kernel_fixture.hpp"
#include "policies/heuristics.hpp"
#include "policies/ops/local_search/local_search.hpp"
#include "strategy/controller_observation.hpp"
#include "rules/registry.hpp"

TEST(publication_and_selection) {
  Kernel k;
  ScopedHeuristics heuristics(k);
  kernel_reserve_vars(k, 3);
  k.h->saved = {1, 1, -1};
  k.h->best = {-1, 1, 1};
  const auto saved = k.h->saved, best = k.h->best;
  kernel_offer_local_search_partial_hint(k, strategy::LocalSearchKind::DirectCsp,
      {1, -1, 1}, 2, true, {19, strategy::LocalSearchEffortUnit::CspWork});
  assert(k.h->saved == saved && k.h->best == best);
  assert(k.stats.local_search_hints_offered == 1);
  const auto observed = strategy::controller::observe_kernel(k);
  assert(observed.local_search_candidates.size() == 1);
  const auto info = observed.local_search_candidates.front();
  assert(info.id == 256 && info.effort.amount == 19);
  assert(info.known_phases == 3);
  assert(info.formula_touch_epoch == k.touch_epoch && info.external_variables == 3);
  const RuleVTable &op = tactix_rules()[tactix_rule_id("LocalSearchGuidance")];
  assert(op.kind == ActionKind::PolicyOp && op.guard(k));
  uint64_t instances[4]{};
  assert(op.instances(k, instances, 4) == 1 && instances[0] == info.id);
  assert(op.apply_instance(k, info.id) == ApplyResult::Ok);
  assert((k.h->target == std::vector<int8_t>{1, -1, 1}));
  assert((k.h->target_candidate == std::vector<uint64_t>{info.id, info.id, info.id}));
  assert(k.h->saved == saved && k.h->best == best);
  assert(k.stats.local_search_hints_applied == 1);
  assert(k.stats.local_search_target_installs == 1);
  assert(k.stats.local_search_target_eligible_phases == 3);
  assert(k.stats.local_search_target_changed_phases == 3);
  assert(k.stats.local_search_target_matching_phases == 0);
  kernel_offer_local_search_partial_hint(k, strategy::LocalSearchKind::DirectCsp,
      {-1, 2, -1}, 1, true);
  assert(k.stats.local_search_hints_offered == 1);
  assert(kernel_local_search_hint(k, info.id));

  // Exact means the score is known, not that another invocation has the same
  // objective. The producer owns its best; replacement receives a new identity.
  kernel_add_binary_clause(k, internalize(1), internalize(2));
  kernel_offer_local_search_partial_hint(k, strategy::LocalSearchKind::DirectCsp,
      {-1, 1, -1}, 3, true);
  assert(!kernel_local_search_hint(k, info.id));
  const auto target = k.h->target;
  assert(op.apply_instance(k, info.id) == ApplyResult::NoOp);
  assert(k.h->target == target && k.stats.local_search_hints_stale == 1);
  kernel_offer_local_search_partial_hint(k, strategy::LocalSearchKind::Affine, {-1, 1, -1});
  assert(k.stats.local_search_hints_offered == 3);
  assert(k.stats.local_search_hints_replaced == 1);
  const auto selected =
      k.local_search_hints[size_t(strategy::LocalSearchKind::Affine)].id;
  assert(op.apply_instance(k, selected) == ApplyResult::Ok);
  assert((k.h->target == std::vector<int8_t>{-1, 1, -1}));
  assert(k.stats.local_search_target_replaced_phases == 3);
  assert(k.h->saved == saved && k.h->best == best);
  assert(op.apply_instance(k, 99) == ApplyResult::NoOp);
  assert(op.apply_instance(k, 0) == ApplyResult::NoOp); // not a candidate
  const uint64_t direct =
      k.local_search_hints[size_t(strategy::LocalSearchKind::DirectCsp)].id;
  assert(op.apply_instance(k, direct) == ApplyResult::Ok); // provenance installs too
  assert(k.stats.local_search_target_matching_phases >= 3);
  const uint32_t watermark = k.h->target_assigned = 2;
  const uint64_t installs = k.stats.local_search_target_installs;
  assert(op.apply_instance(k, direct) == ApplyResult::NoOp); // exact repeat is idempotent
  assert(k.h->target_assigned == watermark);
  assert(k.stats.local_search_target_installs == installs);
  assert(k.stats.local_search_target_install_attempts == installs + 1);
  k.h->stable = true;
  const Lit guided = heuristics_decide_lit(k, 0);
  heuristics_note_target_decision(k, guided, true);
  heuristics_note_target_decision(k, guided, false);
  heuristics_note_target_decision(k, negate(guided), true);
  assert(k.stats.local_search_target_decisions == 2);
  assert(k.stats.local_search_target_decision_matches == 1);
  assert(k.stats.local_search_target_decision_overrides == 1);
  assert(k.local_search_last_target_decision_candidate == k.local_search_hints[0].id);
  assert(!k.local_search_last_target_decision_matched);
}

TEST(identity_and_phase_lifecycle) {
  Kernel k;
  ScopedHeuristics h(k);
  kernel_reserve_vars(k, 4);
  kernel_offer_local_search_partial_hint(k, strategy::LocalSearchKind::Parity,
                                         {-1, -1, -1, -1});
  const uint64_t candidate = k.local_search_hints[2].id;
  kernel_assign_unit(k, internalize(1));
  assert(!kernel_propagate(k));
  k.var_status.assign(k.nvars, VarStatus::Active);
  k.var_status[1] = VarStatus::Eliminated;
  heuristics_deactivate_var(k, 1);
  --k.unassigned_active;
  assert(kernel_compact_variables(k));
  kernel_reserve_vars(k, 4); // new external identity, no candidate polarity
  k.h->saved.assign(4, 1);
  k.h->best.assign(4, 1);
  k.h->target.assign(4, 1);
  assert(local_search_guidance_apply_candidate(k, candidate) == ApplyResult::Ok);
  assert((k.h->target == std::vector<int8_t>{1, -1, -1, 1}));
  assert(k.h->target_candidate[0] == 0);
  assert(k.h->target_candidate[1] == candidate);
  assert(k.h->target_candidate[2] == candidate);
  assert(k.h->target_candidate[3] == 0);
  assert((k.h->saved == std::vector<int8_t>(4, 1)) && k.h->saved == k.h->best);
  assert(k.h->target_assigned == 0);
  k.h->stable = false;
  assert(!negated(heuristics_decide_lit(k, 1))); // focused saved phase preserved
  k.h->stable = true;
  assert(negated(heuristics_decide_lit(k, 1))); // target-consuming configuration
  kernel_assign_decision(k, make_lit(1, false));
  assert(!local_search_guidance_guard(k));
  kernel_update_target_phases(k);
  assert(k.h->target[1] == 1); // native capture supersedes the advice
  assert(k.h->target_candidate[1] == 0);
  assert(k.stats.local_search_target_overwritten_native == 1);
  kernel_backtrack(k, 0);
  kernel_check_invariants(k);
}

TEST(partial_publication_and_identity_lifetime) {
  Kernel k;
  ScopedHeuristics h(k);
  kernel_reserve_vars(k, 3);
  const auto kind = strategy::LocalSearchKind::Affine;
  kernel_offer_local_search_partial_hint(k, kind, {1, 0, -1}, 4, true);
  const auto first = k.local_search_hints[1].id;
  assert(k.local_search_hints[1].known_phases == 2);
  k.h->saved.assign(3, -1);
  k.h->best.assign(3, 1);
  k.h->target = {-1, -1, 1};
  assert(local_search_guidance_apply_candidate(k, first) == ApplyResult::Ok);
  assert((k.h->target == std::vector<int8_t>{1, -1, -1}));
  assert((k.h->saved == std::vector<int8_t>(3, -1)));
  assert((k.h->best == std::vector<int8_t>(3, 1)));
  for (const std::vector<int8_t> &invalid :
       {std::vector<int8_t>{0, 0, 0}, {1, 2, 0}, {-2, 0, 1}, {1}}) {
    kernel_offer_local_search_partial_hint(k, kind, invalid);
    assert(k.local_search_hints[1].id == first);
    assert(k.local_search_publication == 1);
  }
  // Resetting instrumentation cannot make an old replay identity current again.
  k.stats.local_search_hints_offered = 0;
  kernel_offer_local_search_partial_hint(k, kind, {0, 1, 0});
  assert(k.local_search_hints[1].id != first);
  assert(!kernel_local_search_hint(k, first));
  const auto second = k.local_search_hints[1].id;
  k.local_search_publication = strategy::LOCAL_SEARCH_GENERATION_MAX;
  kernel_offer_local_search_partial_hint(k, kind, {-1, 0, 0});
  kernel_offer_local_search_partial_hint(k, kind, {1, 1, 1});
  assert(k.local_search_hints[1].id == second);
  assert(k.stats.local_search_hints_offered == 1);
}

TEST(publication_counts_phases_across_proof_only_holes) {
  Kernel k = kernel_with_vars(2);
  Var first;
  assert(kernel_reserve_proof_variables(k, 100, first) && first == 2);
  assert(kernel_new_extension_vars(k, 1) == 2);
  kernel_offer_local_search_partial_hint(k, strategy::LocalSearchKind::Affine,
                                         {1, 0, -1});
  const auto &hint = k.local_search_hints[1];
  assert(hint.known_phases == 2 && hint.external_phases.size() == 103);
  assert(hint.external_phases[0] == 1 && hint.external_phases[1] == 0 &&
         hint.external_phases[102] == -1);
  assert(std::all_of(hint.external_phases.begin() + 2,
                     hint.external_phases.begin() + 102,
                     [](int8_t value) { return value == 0; }));
  kernel_offer_local_search_partial_hint(k, strategy::LocalSearchKind::Affine,
                                         {0, -1, 1});
  assert(hint.known_phases == 2 && k.stats.local_search_hint_phases_offered == 4);
}
