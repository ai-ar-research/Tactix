#include "rules/condition/condition.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace tactix {
namespace {

int8_t lit_value(Lit lit) { return negated(lit) ? -1 : 1; }

bool live_clause_is(const Clause *candidate, const std::vector<Lit> &sorted) {
  if (candidate->garbage() || candidate->size != sorted.size())
    return false;
  std::vector<Lit> lits(candidate->begin(), candidate->end());
  std::sort(lits.begin(), lits.end());
  return lits == sorted;
}

// Test ¬C ∧ D => T_W(D): under ¬T_W(D) every unaffected literal of D must be
// false and a witness-true literal satisfies it; only units are involved.
bool preserved(const Lit *lits, uint32_t size,
               const std::vector<int8_t> &witness_values,
               std::vector<int8_t> &forced,
               std::vector<Var> &temporary) {
  for (uint32_t i = 0; i < size; ++i) {
    const Lit lit = lits[i];
    if (witness_values[var_of(lit)] == lit_value(lit))
      return true;
  }
  temporary.clear();
  bool consistent = true;
  for (uint32_t i = 0; i < size; ++i) {
    const Lit lit = lits[i];
    const Var v = var_of(lit);
    if (witness_values[v])
      continue;
    const int8_t want = -lit_value(lit);
    if (forced[v] && forced[v] != want) {
      consistent = false;
      break;
    }
    if (!forced[v]) {
      forced[v] = want;
      temporary.push_back(v);
    }
  }
  bool counterexample = false;
  if (consistent)
    for (uint32_t i = 0; i < size; ++i) {
      const Lit lit = lits[i];
      if (forced[var_of(lit)] != -lit_value(lit)) {
        counterexample = true;
        break;
      }
    }
  for (const Var v : temporary)
    forced[v] = 0;
  return !counterexample;
}

} // namespace

RuleEligibility condition_guard(const Kernel &k) {
  RuleEligibility result;
  return result.fact("consistent", !k.inconsistent)
      .fact("root-level", k.level == 0)
      .fact("no-conflict", !k.conflict_valid)
      .fact("no-pending", !k.pending.valid)
      .fact("propagated", kernel_propagation_fixpoint(k));
}

bool condition_prepare(Kernel &k, const ConditionInstance &instance,
                       ConditionPrepared &prepared) {
  if (!condition_guard(k) || kernel_stop_requested(k))
    return false;
  const auto &clause = instance.clause;
  const auto &witness = instance.witness;
  if (clause.size() < 2 || witness.empty() ||
      clause.size() > UINT32_MAX || witness.size() > UINT32_MAX)
    return false;

  std::vector<Lit> sorted = clause;
  std::sort(sorted.begin(), sorted.end());
  std::vector<int8_t> witness_values(k.nvars, 0);
  std::vector<Var> witness_external_vars;
  witness_external_vars.reserve(witness.size());
  bool satisfies_candidate = false;
  bool root_satisfies_candidate = false;
  for (size_t i = 0; i < sorted.size(); ++i) {
    const Lit lit = sorted[i];
    if (var_of(lit) >= k.nvars ||
        (i && var_of(sorted[i - 1]) == var_of(lit)))
      return false;
    root_satisfies_candidate |= k.values[lit] > 0;
  }
  for (const Lit external : witness) {
    const Var ev = var_of(external);
    if (ev >= k.external_to_internal.size())
      return false;
    witness_external_vars.push_back(ev);
    if (ev < k.fixed_external_values.size() &&
        k.fixed_external_values[ev] &&
        k.fixed_external_values[ev] != lit_value(external))
      return false;
    const Var v = k.external_to_internal[ev];
    if (v == INVALID_VAR)
      continue; // no live clause can mention this compacted identity
    const Lit lit = make_lit(v, negated(external));
    if (k.values[lit] < 0)
      return false;
    witness_values[v] = lit_value(lit);
    satisfies_candidate |= std::binary_search(sorted.begin(), sorted.end(), lit);
  }
  std::sort(witness_external_vars.begin(), witness_external_vars.end());
  if (std::adjacent_find(witness_external_vars.begin(),
                         witness_external_vars.end()) !=
      witness_external_vars.end())
    return false;
  if (!satisfies_candidate)
    return false;

  Ref target = INVALID_REF;
  if (sorted.size() == 2) {
    if (!kernel_binary_live(k, sorted[0], sorted[1]))
      return false;
  } else {
    for (const auto [ref, current] : arena_records(k.arena)) {
      if (live_clause_is(current, sorted)) {
        target = ref;
        break;
      }
      if (kernel_stop_requested(k))
        return false;
    }
    if (target == INVALID_REF)
      return false;
  }

  // A root fact satisfies C: no cube repair can trigger and the implication
  // scan is vacuous. Deletion still retires a possible root reason.
  if (!root_satisfies_candidate) {
    std::vector<int8_t> forced(k.nvars, 0);
    for (Var v = 0; v < k.nvars; ++v)
      forced[v] = k.values[make_lit(v, false)];
    for (const Lit lit : sorted)
      forced[var_of(lit)] = -lit_value(lit);
    std::vector<Var> temporary;
    for (const auto [ref, current] : arena_records(k.arena)) {
      // F |= R, so a repaired model of the irredundant formula also satisfies
      // R; no local R check (CaDiCaL-style conditional autarkies).
      if (!current->garbage() && !current->redundant() &&
          !preserved(current->lits, current->size, witness_values, forced,
                     temporary))
        return false;
      if (kernel_stop_requested(k))
        return false;
    }
    for (Lit a = 0; a < 2 * k.nvars; ++a) {
      for (const WatchEntry entry : k.watches.entries(a)) {
        if (!entry.binary() || entry.other() <= a)
          continue;
        const Lit pair[2] = {a, entry.other()};
        if (!preserved(pair, 2, witness_values, forced, temporary))
          return false;
        if (kernel_stop_requested(k))
          return false;
      }
      if (kernel_stop_requested(k))
        return false;
    }
  }
  if (kernel_stop_requested(k))
    return false;

  // Reserve the reconstruction record (both full vectors) before deleting.
  const size_t words = clause.size() + witness.size() + 3;
  if (words < clause.size() ||
      words > k.reconstruction.max_size() - k.reconstruction.size())
    return false;
  k.reconstruction.reserve(k.reconstruction.size() + words);
  prepared.target = target;
  if (target == INVALID_REF)
    prepared.first = sorted[0], prepared.second = sorted[1];
  return true;
}

ApplyResult condition_commit(Kernel &k, const ConditionInstance &instance,
                             const ConditionPrepared &prepared) {
  const auto &clause = instance.clause;
  const auto &witness = instance.witness;
  const bool binary = prepared.target == INVALID_REF;
  ScopedWeakeningCapture capture(k, WeakeningFamily::Condition,
      kernel_population_clause(k, clause.data(), clause.size()),
      PopulationClauseView::internal_lits(witness.data(), witness.size()),
      binary ? 0 : clause_at(k.arena, prepared.target)->id(), binary, binary,
      uint64_t(clause.size()) + witness.size() + 3);
  if (prepared.target == INVALID_REF) {
    if (!kernel_delete_binary_all_copies(k, prepared.first, prepared.second))
      return ApplyResult::NoOp;
  } else {
    Clause *current = clause_at(k.arena, prepared.target);
    kernel_delete_clause(k, current);
  }
  kernel_push_cube_witness(k, clause.data(),
                           static_cast<uint32_t>(clause.size()),
                           witness.data(),
                           static_cast<uint32_t>(witness.size()));
  capture.commit();
  return ApplyResult::Ok;
}

bool condition_apply_explicit(Kernel &k, const ConditionInstance &instance) {
  ConditionPrepared prepared;
  return condition_prepare(k, instance, prepared) &&
         condition_commit(k, instance, prepared) == ApplyResult::Ok;
}

ApplyResult condition_apply(Kernel &) {
  // General cube discovery belongs to a policy producer. Explicit caller
  // tuples are never constrained by that producer's budget or ordering.
  return ApplyResult::NoOp;
}

TACTIX_REGISTER_RULE(Condition, RuleTier::Inprocess, condition_guard,
                     condition_apply);

} // namespace tactix
