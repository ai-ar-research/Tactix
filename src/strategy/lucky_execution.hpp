#pragma once

#include "rules/lucky/opportunities.hpp"
#include "rules/lucky/graph_labeling_model.hpp"
#include "rules/lucky/lucky.hpp"
#include "rules/lucky/ramsey_startup.hpp"

namespace tactix::execution {

// Native opportunities under already established entry/guard conditions.
// Public Lucky instances still own root closure and their frozen payloads.
// Compile-time identities preserve native static dispatch and parameter wires.
enum class LuckyOpportunity : uint8_t {
  Cascade, Parity, Onehot, Affine, DirectCsp, BalancedSignature, Fermat, Cerny,
  LookupCircuit, Simon, Stconn, SignedCardinality, ExactCover, IndependentSet,
  StartupParity, StartupCount, GraphLabeling, StartupRamsey, ParityProof,
  ExactOneProof, StartupMatchingCount, StartupAffineQuotient,
};

template <LuckyOpportunity Opportunity>
constexpr uint64_t lucky_feedback_instance() {
  if constexpr (Opportunity == LuckyOpportunity::Cascade) return INSTANCE_CANONICAL;
  else if constexpr (Opportunity == LuckyOpportunity::StartupParity) return LUCKY_STARTUP_PARITY;
  else if constexpr (Opportunity == LuckyOpportunity::StartupCount) return LUCKY_STARTUP_COUNT;
  else if constexpr (Opportunity == LuckyOpportunity::StartupRamsey) return LUCKY_STARTUP_RAMSEY;
  else if constexpr (Opportunity == LuckyOpportunity::StartupMatchingCount) return LUCKY_STARTUP_MATCHING_COUNT;
  else if constexpr (Opportunity == LuckyOpportunity::StartupAffineQuotient) return LUCKY_STARTUP_AFFINE_QUOTIENT;
  else return 5 + static_cast<uint64_t>(Opportunity);
}

static_assert(lucky_feedback_instance<LuckyOpportunity::ParityProof>() == LUCKY_PARITY_PROOF);
static_assert(lucky_feedback_instance<LuckyOpportunity::ExactOneProof>() == LUCKY_EXACT_ONE_PROOF);

// The admission predicate behind each Lucky instance (lucky.cpp
// lucky_apply_instance's guarded runs, and the guards DefaultPolicy tests
// before its startup Ramsey/count opportunities).
inline bool lucky_instance_admissible(const Kernel &k, uint64_t instance) {
  switch (instance) {
  case INSTANCE_CANONICAL: return true;
  case lucky_feedback_instance<LuckyOpportunity::Parity>(): case LUCKY_PARITY_PROOF: return parity_model_guard(k);
  case lucky_feedback_instance<LuckyOpportunity::Onehot>(): case lucky_feedback_instance<LuckyOpportunity::DirectCsp>():
  case LUCKY_EXACT_ONE_PROOF: return onehot_model_guard(k);
  case lucky_feedback_instance<LuckyOpportunity::Affine>(): return affine_model_guard(k);
  case lucky_feedback_instance<LuckyOpportunity::BalancedSignature>(): return balanced_signature_model_guard(k);
  case lucky_feedback_instance<LuckyOpportunity::Fermat>(): return fermat_model_guard(k);
  case lucky_feedback_instance<LuckyOpportunity::Cerny>(): return cerny_model_guard(k);
  case lucky_feedback_instance<LuckyOpportunity::LookupCircuit>(): return lookup_circuit_model_guard(k);
  case lucky_feedback_instance<LuckyOpportunity::Simon>(): return simon_model_guard(k);
  case lucky_feedback_instance<LuckyOpportunity::Stconn>(): return stconn_proof_guard(k);
  case lucky_feedback_instance<LuckyOpportunity::SignedCardinality>(): return signed_cardinality_proof_guard(k);
  case lucky_feedback_instance<LuckyOpportunity::ExactCover>(): return exact_cover_model_guard(k);
  case lucky_feedback_instance<LuckyOpportunity::IndependentSet>(): return independent_set_model_guard(k);
  case LUCKY_STARTUP_PARITY: return startup_parity_guard(k);
  case LUCKY_STARTUP_COUNT:
  case LUCKY_STARTUP_MATCHING_COUNT: return count_preservation_guard(k);
  case LUCKY_STARTUP_AFFINE_QUOTIENT: return startup_affine_quotient_guard(k);
  case LUCKY_STARTUP_RAMSEY: return ramsey_startup_guard(k);
  case LUCKY_GRAPH_LABELING:
  case LUCKY_GRAPH_AUTHENTICATE:
  case LUCKY_GRAPH_CONTINUE: return graph_labeling_model_guard(k);
  default: return !lucky_unknown_instance(instance);
  }
}

template <LuckyOpportunity Opportunity> struct LuckyRequest {};

template <LuckyOpportunity Opportunity>
ApplyResult execute_action(Kernel &k, LuckyRequest<Opportunity>) {
  if constexpr (Opportunity == LuckyOpportunity::Cascade)
    return lucky_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::Parity)
    return parity_model_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::Onehot)
    return onehot_model_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::Affine)
    return affine_model_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::DirectCsp)
    return direct_csp_model_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::BalancedSignature)
    return balanced_signature_model_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::Fermat)
    return fermat_model_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::Cerny)
    return cerny_model_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::LookupCircuit)
    return lookup_circuit_model_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::Simon)
    return simon_model_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::Stconn)
    return stconn_proof_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::SignedCardinality)
    return signed_cardinality_proof_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::ExactCover)
    return exact_cover_model_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::IndependentSet)
    return independent_set_model_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::GraphLabeling)
    return graph_labeling_model_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::StartupRamsey)
    return ramsey_startup_action(k);
  else if constexpr (Opportunity == LuckyOpportunity::StartupParity)
    return startup_parity_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::ParityProof)
    return parity_refutation_apply(
        k, strategy::ParityModelParameters::from_kernel(k));
  else if constexpr (Opportunity == LuckyOpportunity::ExactOneProof)
    return exact_one_refutation_apply(
        k, strategy::OnehotModelParameters::from_kernel(k));
  else if constexpr (Opportunity == LuckyOpportunity::StartupMatchingCount)
    return matching_count_apply(k);
  else if constexpr (Opportunity == LuckyOpportunity::StartupAffineQuotient)
    return startup_affine_quotient_apply(k);
  else {
    static_assert(Opportunity == LuckyOpportunity::StartupCount);
    return count_preservation_apply(k);
  }
}

enum class GraphLabelingOperation : uint8_t { Authenticate, Continue };
struct GraphLabelingActionRequest {
  GraphLabelingOperation operation;
  strategy::GraphLabelingParameters parameters;
};
struct GraphLabelingActionResult {
  ApplyResult result = ApplyResult::NoOp;
  GraphLabelingAuthenticationResult authentication;
  GraphLabelingSliceResult slice;
};
inline GraphLabelingActionResult execute_action(
    Kernel &k, const GraphLabelingActionRequest &request) {
  GraphLabelingActionResult result;
  if (!request.parameters.valid() || !graph_labeling_model_guard(k)) return result;
  strategy::ScopedRuleParameters<strategy::GraphLabelingParameters> parameters(
      k, request.parameters);
  if (request.operation == GraphLabelingOperation::Authenticate) {
    result.authentication = graph_labeling_model_authenticate(k, k.graph_labeling_session);
    if (result.authentication.status == GraphLabelingAuthenticationStatus::Authenticated &&
        result.authentication.work)
      result.result = ApplyResult::Ok;
  } else if (request.operation == GraphLabelingOperation::Continue) {
    result.slice = graph_labeling_model_slice(k, k.graph_labeling_session);
    result.result = result.slice.result;
  }
  return result;
}

struct LuckyProbeRequest {
  uint64_t probe = LUCKY_ALL_TRUE;
};
inline ApplyResult execute_action(Kernel &k, const LuckyProbeRequest &request) {
  return lucky_apply_probe(k, request.probe);
}

} // namespace tactix::execution
