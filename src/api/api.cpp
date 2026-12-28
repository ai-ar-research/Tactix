// C API implementation. The public `tactix` alias is renamed while parsing the
// header so it does not collide with the internal namespace; `struct
// tactix_solver` and the C symbols are unchanged.
#define tactix tactix_c_handle
#include "tactix.h"
#undef tactix
#include "frontend/dsr_follow_on.hpp"
#include "frontend/parse.hpp"
#include "api/api_internal.hpp"
#include "api/parameter_fields.hpp"
#include "session/query_kernel.hpp"
#include "policies/heuristics.hpp"
#include "policies/reasoning.hpp"
#include "kernel/kernel.hpp"
#include "policies/default_policy.hpp"
#include "strategy/bve_schedule.hpp"
#include "policies/strategy_settings.hpp"
#include "diagnostics/rule_journal.hpp"
#include "proof/proof.hpp"
#include "rules/analyze/analyze.hpp"
#include "rules/analyze/conflict_er.hpp"
#include "rules/decide/decide.hpp"
#include "rules/condition/condition.hpp"
#include "rules/extended_resolution/extended_resolution.hpp"
#include "rules/factor/fx.hpp"
#include "rules/lucky/opportunities.hpp"
#include "rules/propagate/propagate.hpp"
#include "rules/structural_action_guard.hpp"
#include "rules/registry.hpp"
#include "strategy/conflict_analysis_execution.hpp"
#include "strategy/execution_scope.hpp"
#include "strategy/semantic_variable_advice.hpp"
#include "strategy/guidance_execution.hpp"
#include "strategy/heuristic_execution.hpp"
#include "strategy/online_inprocess.hpp"
#include "strategy/region_program.hpp"
#include "strategy/parameter_execution.hpp"
#include "strategy/phase_execution.hpp"
#include "strategy/publication_execution.hpp"
#include "strategy/reduction_execution.hpp"
#include "strategy/representation_execution.hpp"
#include "strategy/root_execution.hpp"
#include "strategy/scoped_rule_parameters.hpp"
#include "strategy/slot_execution.hpp"
#include "strategy/structural_action_sessions.hpp"
#include "strategy/work_execution.hpp"
#include "strategy/bve_invocation.hpp"
#include "policies/rule_publication.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace tactix;

static_assert(TACTIX_SEQUENCE_BUDGET_STOP == static_cast<int>(strategy::BudgetExhaustionPolicy::Stop));
static_assert(TACTIX_SEQUENCE_BUDGET_CONTINUE == static_cast<int>(strategy::BudgetExhaustionPolicy::Continue));
static_assert(TACTIX_SEQUENCE_BUDGET_FINISH_ROUND == static_cast<int>(strategy::BudgetExhaustionPolicy::FinishRoundThenStop));
static_assert(TACTIX_RULE_RESULT_NO_OP == static_cast<int>(ApplyResult::NoOp));
static_assert(TACTIX_BUDGET_STATUS_EXHAUSTED == static_cast<int>(strategy::BudgetStatus::Exhausted));

struct tactix_solver {
  Kernel owned_kernel;
  // Named settings of the default strategy (tactix_set_default_option).
  StrategySettings owned_options;
  Heuristics owned_heuristics; // the session owns H, Kernel holds a non-owning
                         // pointer. Outlives every solve(), so tactix_decide
                         // before any solve still has an H.
  Proof owned_proof;
  StructuralActionSessions owned_services{owned_kernel};
  Kernel &kernel=owned_kernel;
  StrategySettings &default_options=owned_options;
  Heuristics &heuristics=owned_heuristics;
  Proof &proof=owned_proof;
  StructuralActionSessions &structural_action_sessions=owned_services;
  session::QueryKernel *query_owner=nullptr;
  session::KernelTicket query_ticket;
  DefaultPolicy *query_policy=nullptr;
  // The search schedules every tactix_cdcl_run continues (tactix_cdcl_*).
  std::unique_ptr<DefaultPolicy> search_episodes;
  volatile sig_atomic_t *query_stop=nullptr;
  volatile sig_atomic_t *saved_query_stop=nullptr;
  const volatile sig_atomic_t *saved_interrupt=nullptr;
  uint64_t *saved_tick_sink=nullptr;
  session::QuerySolveStatus query_status=session::QuerySolveStatus::Complete;
  std::vector<Lit> scratch;
  bool input_completed = false;
  bool pending_input_proof = false;
  uint64_t model_strategy_epoch = UINT64_MAX;
  session::ModelStatus query_model_status=session::ModelStatus::InvalidValue;
  int guidance_publication = TACTIX_GUIDANCE_DISCARD;
  // Additive and lazy: ordinary tactix_solve sessions retain the pre-online
  // object layout's allocation behavior and never construct program vectors.
  std::unique_ptr<strategy::OnlineInprocessExecutor> online;
  // Created only for independent public online continuations. Weak owners
  // reject stale handles even if a later execution view reuses this address.
  std::shared_ptr<const int> online_lifetime;
  std::unique_ptr<strategy::RegionProgram> regions;
  // The encoding tactix_read_parameters last returned (api_observe.cpp).
  std::shared_ptr<void> observe_scratch;
  // The default strategy's configuration as DefaultPolicy runs it, which
  // tactix_strategy_* and STRATEGY profile readback report.
  std::optional<DefaultStrategyConfig> strategy_configuration;
  std::unique_ptr<DefaultBranching> public_random_population;
  // The open BVE schedule (tactix_bve_schedule_*), which the kernel's BVE
  // score notifications update.
  std::unique_ptr<strategy::BveOrdering> bve_schedule;
  // The configured structured-root stage (tactix_stage_*) and the
  // SR-discovery allowance its advances charge.
  std::unique_ptr<strategy::OnlineStrategySequence> structured_stage;
  std::unique_ptr<strategy::Allowance> sr_discovery;
  // The recorded affine source census, if one is.
  std::optional<std::array<uint64_t, 13>> affine_census;
  // The startup retention scope (TACTIX_SUPPORT_STARTUP_RETENTION): whether
  // open, and the retention it replaced.
  bool startup_retention = false;
  const std::unordered_set<uint32_t> *retention_before = nullptr;
  // Execution contexts entered through tactix_support, innermost last.
  std::vector<std::pair<execution::ExecutionContext,
                        execution::ExecutionContextState>> contexts;
  // The inprocessing phase bracket entered through tactix_support: its
  // default Factor selection and occurrence index outlive the bracket, which
  // closes before them. `phase_contexts` is the
  // context depth at entry; contexts nest strictly inside the bracket.
  DefaultFactorMatch phase_factor_selection;
  OccIndex phase_occurrences;
  size_t phase_contexts = 0;
  execution::InprocessPhase phase;
  std::unique_ptr<DefaultFactorDose> factor_dose;
  tactix_solver() {
    kernel.h = &heuristics;
    kernel.saved_phases = &heuristics.saved;
    // Match the CLI/reference default; rule-level fixtures using a bare Kernel
    // can still exercise the non-reuse path explicitly.
    kernel.conflict_reuse = true;
    kernel.bve_gate_mask = BVE_GATE_KISSAT_DEFAULT;
  }
  tactix_solver(session::QueryKernel &q,DefaultPolicy &policy,StrategySettings &options,
      volatile sig_atomic_t *stop)
      :kernel(*q.kernel(q.ticket())),default_options(options),heuristics(*kernel.h),
       proof(*kernel.proof),structural_action_sessions(*q.execution_services(q.ticket())),
       query_owner(&q),query_ticket(q.ticket()),query_policy(&policy),query_stop(stop),
       saved_query_stop(kernel.stop),saved_interrupt(kernel.interrupt),
       saved_tick_sink(kernel.tick_sink),input_completed(true) {
    kernel.stop=stop;
    kernel.interrupt=nullptr;
  }
  ~tactix_solver() {
    bve_schedule.reset();
    const auto leave_context = [&] {
      execution::leave_execution_context(kernel, contexts.back().first,
                                         contexts.back().second);
      contexts.pop_back();
    };
    if (phase.open()) {
      while (contexts.size() > phase_contexts) leave_context();
      phase.abandon();
    }
    while (!contexts.empty()) leave_context();
    if (startup_retention) kernel.substitute_retention=retention_before;
    if (query_owner) {
      kernel.stop=saved_query_stop;
      kernel.interrupt=saved_interrupt;
      kernel.tick_sink=saved_tick_sink;
    }
  }
};

struct tactix_online_executor {
  const tactix_solver *owner;
  std::weak_ptr<const int> lifetime;
  strategy::OnlineStrategyExecutor executor;
  bool configured = false, root_program = false;
  bool valid(const tactix_solver *s) const {
    return s && owner == s && !lifetime.expired();
  }
};

struct tactix_bve_order {
  const tactix_solver *owner;
  std::weak_ptr<const int> lifetime;
  uint64_t epoch;
  strategy::BveParameters parameters;
  bool stable;
  bool active=false, release_pending=false;
  strategy::BveOrdering ordering;
  struct Operation {
    tactix_bve_order &order;
    explicit Operation(tactix_bve_order &o):order(o) {order.active=true;}
    ~Operation();
  };
  struct Connection {
    strategy::BveOrdering &ordering;
    explicit Connection(tactix_bve_order &o):ordering(o.ordering) {ordering.connect();}
    ~Connection() {ordering.disconnect();}
  };
  tactix_bve_order(tactix_solver *s,const uint64_t *instances,uint32_t count)
      :owner(s),lifetime(s->online_lifetime),epoch(s->kernel.strategy_epoch),
       parameters(strategy::BveParameters::from_kernel(s->kernel)),stable(s->kernel.h->stable),
       ordering(s->kernel,instances,count,false) {}
  bool valid(const tactix_solver *s) const {
    return s&&owner==s&&!active&&!lifetime.expired()&&epoch==s->kernel.strategy_epoch&&
        s->phase.open()&&s->phase.eliminate()&&s->phase.occurrences_open()&&
        s->kernel.dense==&s->phase_occurrences&&!s->kernel.bve_score_update_hook&&
        !s->kernel.bve_occurrence_count_image&&s->kernel.h&&stable==s->kernel.h->stable&&
        parameters==strategy::BveParameters::from_kernel(s->kernel);
  }
};

tactix_bve_order::Operation::~Operation() {
  order.active=false;
  if(order.release_pending)delete &order;
}

extern "C" {
static void input_complete(tactix_solver *solver);
static int result_code(tactix_solver *solver, ApplyResult result);
}

// Internal introspection of the opaque C handle, for fixed tests and for
// api_work.cpp's additive entry points; neither depends on the handle layout.
namespace tactix::api_detail {
void *create_query_execution(session::QueryKernel &q,DefaultPolicy &policy,
    StrategySettings &options,volatile sig_atomic_t *stop) {
  if(!q.kernel(q.ticket()) || !q.execution_services(q.ticket()))return nullptr;
  return new ::tactix_solver(q,policy,options,stop);
}
void destroy_query_execution(void *opaque) {delete static_cast<::tactix_solver *>(opaque);}
bool query_execution_settled(void *opaque) {
  const auto &s=*static_cast<::tactix_solver *>(opaque);
  return s.contexts.empty() && !s.phase.open() && !s.bve_schedule &&
      !s.startup_retention && !s.kernel.inprocessing &&
      !s.kernel.warming && !s.kernel.phase_saving_suppressed &&
      !s.kernel.probing.recording && s.kernel.large_watches_connected &&
      !s.kernel.dense && !s.kernel.arena_ordering && !s.kernel.pending.valid &&
      (!s.kernel.affine_matrix_search_session ||
       !s.kernel.affine_matrix_search_session->has_deferred_reason());
}
session::QuerySolveStatus query_execution_status(void *opaque) {
  return static_cast<::tactix_solver *>(opaque)->query_status;
}
Kernel &kernel_for_fixed_testing(void *opaque) {
  assert(opaque);
  return static_cast<::tactix_solver *>(opaque)->kernel;
}
void complete_input(void *opaque) {
  assert(opaque);
  input_complete(static_cast<::tactix_solver *>(opaque));
}
std::shared_ptr<void> &observe_scratch(void *opaque) {
  assert(opaque);
  return static_cast<::tactix_solver *>(opaque)->observe_scratch;
}
DefaultStrategyConfig &strategy_configuration(void *opaque) {
  assert(opaque);
  auto &s = *static_cast<::tactix_solver *>(opaque);
  if (!s.strategy_configuration) {
    ScopedStrategySettings scoped(&s.default_options);
    auto &config = s.strategy_configuration.emplace(shipped_default_strategy_config());
    configure_strategy_options(config);
    if (s.query_owner) pose_query_programs(config);
  }
  return *s.strategy_configuration;
}
std::unique_ptr<strategy::BveOrdering> &bve_schedule(void *opaque) {
  assert(opaque);
  return static_cast<::tactix_solver *>(opaque)->bve_schedule;
}
std::unique_ptr<strategy::OnlineStrategySequence> &structured_stage(void *opaque) {
  assert(opaque);
  return static_cast<::tactix_solver *>(opaque)->structured_stage;
}
std::unique_ptr<strategy::Allowance> &sr_discovery(void *opaque) {
  assert(opaque);
  return static_cast<::tactix_solver *>(opaque)->sr_discovery;
}
namespace {
constexpr std::pair<int, uint64_t Stats::*> TICK_ATTRIBUTIONS[] = {
    {TACTIX_STAT_PROBE_TICKS, &Stats::probe_ticks},
    {TACTIX_STAT_HBR_TICKS, &Stats::hbr_ticks},
    {TACTIX_STAT_BACKBONE_TICKS, &Stats::backbone_ticks},
    {TACTIX_STAT_VIVIFY_TICKS, &Stats::vivify_ticks},
    {TACTIX_STAT_INSTANTIATE_TICKS, &Stats::instantiate_ticks}};
} // namespace
uint64_t Stats::*tick_attribution_counter(int stat) {
  for (const auto &[id, counter] : TICK_ATTRIBUTIONS)
    if (id == stat) return counter;
  return nullptr;
}
int tick_attribution_stat(uint64_t Stats::*counter) {
  for (const auto &[id, member] : TICK_ATTRIBUTIONS)
    if (counter && member == counter) return id;
  return TACTIX_TICK_ATTRIBUTION_NONE;
}
strategy::RegionProgram *regions(void *opaque) {
  assert(opaque);
  return static_cast<::tactix_solver *>(opaque)->regions.get();
}
size_t regions_pending(void *opaque) {
  const auto &regions = static_cast<::tactix_solver *>(opaque)->regions;
  return regions ? regions->pending() : 0;
}
std::optional<std::array<uint64_t, 13>> &affine_census(void *opaque) {
  assert(opaque);
  return static_cast<::tactix_solver *>(opaque)->affine_census;
}
// The source-population identity an empty affine census answers for: learned
// additions and in-place simplifications change it.
std::array<uint64_t, 13> affine_census_stamp(void *opaque) {
  const Kernel &kernel = kernel_for_fixed_testing(opaque);
  return {kernel.arena_generation, kernel.touch_epoch, kernel.touch_fixed_head,
          kernel.next_clause_id, kernel.affine_semantic_namespace_epoch, kernel.arena.size(),
          kernel.nvars, kernel.external_to_internal.size(),
          kernel.proof ? kernel.proof->premise_epoch() : 0,
          static_cast<uint64_t>(reinterpret_cast<uintptr_t>(kernel.proof)),
          kernel.stats.root_assignments, kernel.affine_trail_retraction_epoch,
          kernel.trail.size()};
}
const strategy::OnlineStrategyProgram *online_program_for_fixed_testing(void *opaque) {
  assert(opaque);
  const auto &online = static_cast<::tactix_solver *>(opaque)->online;
  return online ? &online->program() : nullptr;
}
}

namespace {

bool has_sat_assignment(const Kernel &kernel) {
  return !kernel.inconsistent && kernel.unassigned_active == 0 &&
         !kernel.conflict_valid && !kernel.pending.valid &&
         kernel_propagation_fixpoint(kernel);
}

session::ModelStatus query_model(tactix_solver *solver) {
  const auto projection=solver->query_owner->projection_state(solver->query_ticket);
  if(!solver->query_owner->kernel(solver->query_ticket) || projection.restore)
    return session::ModelStatus::InvalidQuery;
  if(projection.invalid_model)return session::ModelStatus::InvalidValue;
  if(!solver->kernel.model_extended || solver->model_strategy_epoch!=solver->kernel.strategy_epoch) {
    solver->query_model_status=solver->query_owner->check_model(solver->query_ticket).status;
    solver->model_strategy_epoch=solver->kernel.strategy_epoch;
  }
  return solver->query_model_status;
}

void prepare_external_model(tactix_solver *solver) {
  if(solver->query_owner) {
    const auto model=query_model(solver);
    if(model!=session::ModelStatus::Valid && model!=session::ModelStatus::FalsifiedAssumption)
      solver->query_status=model==session::ModelStatus::InvalidQuery?
          session::QuerySolveStatus::RestorationRequired:session::QuerySolveStatus::InvalidModel;
    return;
  }
  Kernel &kernel = solver->kernel;
  if (kernel.model_extended &&
      solver->model_strategy_epoch == kernel.strategy_epoch)
    return;
  // Model access is a cache, not a change to the resumable search state.
  // Any public rule/configuration transition changes strategy_epoch; an old
  // reconstructed assignment must not survive a restart and new decisions.
  kernel.model_extended = false;
  kernel_extend_model(kernel, /*materialize_internal=*/false);
  solver->model_strategy_epoch = kernel.strategy_epoch;
}

void external_state_change(tactix_solver *solver) {
  ++solver->kernel.strategy_epoch;
  if (solver->query_owner)
    solver->query_owner->drain_learned(solver->query_ticket, solver->query_stop);
}

// An UNSAT answer rests on a complete proof. A DSR proof that met a startup
// counting refutation is written first, by a follow-on solve of the original
// formula under the session's strategy settings and the default configuration.
void certify_unsat(tactix_solver *solver) {
  if(solver->query_owner) {
    if(!solver->query_owner->flush_proof(solver->query_ticket))solver->query_status=session::QuerySolveStatus::ProofFailure;
    return;
  }
  if (solver->proof.dsr_follow_on_pending()) {
    ScopedStrategySettings settings(&solver->default_options);
    const DsrFollowOn follow_on = run_dsr_follow_on(
        solver->kernel, solver->proof, shipped_default_strategy_config(),
        [&](Kernel &kernel) {
          kernel.conflict_reuse = true;
          kernel.bve_gate_mask = strategy_bve_gates(solver->kernel.bve_gate_mask);
        }, nullptr);
    if (follow_on.result != 20)
      proof_error("the DSR follow-on solve did not refute the formula");
  }
  solver->proof.flush();
}

// Every public registry dispatch publishes its rule events through the
// session's selected profile, before invariants are checked or the result is
// observed. NATIVE is DefaultPolicy's executor profile with the same publisher.
template <class Apply>
ApplyResult apply_published(tactix_solver *solver, Apply &&apply) {
  if (solver->guidance_publication == TACTIX_GUIDANCE_NATIVE)
    return execution::execute_action(solver->kernel,
                                     execution::NATIVE_RULE_PUBLICATION,
                                     std::forward<Apply>(apply),
                                     HeuristicRulePublisher{})
        .result;
  return execution::execute_action(
             solver->kernel,
             execution::RuleApplicationRequest{
                 execution::RootPublication::Deferred, false, true},
             std::forward<Apply>(apply), DiscardedRulePublisher{})
      .result;
}

template <class Target, size_t Size>
bool online_enum(int value, const std::array<Target, Size> &mapping,
                 Target &out) {
  if (value < 0 || static_cast<size_t>(value) >= mapping.size())
    return false;
  out = mapping[static_cast<size_t>(value)];
  return true;
}

bool online_repeat(int mode, uint64_t limit, strategy::RepeatSpec &out) {
  strategy::RepeatMode mapped;
  static constexpr std::array mapping{
      strategy::RepeatMode::Once, strategy::RepeatMode::Count,
      strategy::RepeatMode::UntilScopedFixpoint,
      strategy::RepeatMode::UntilSizeScaledFixpoint};
  if (!online_enum(mode, mapping, mapped))
    return false;
  out = {mapped, limit};
  return true;
}

bool online_post_application(int value, strategy::PostApplication &out) {
  static constexpr std::array mapping{
      strategy::PostApplication::None, strategy::PostApplication::Propagate,
      strategy::PostApplication::ForwardClosure};
  return online_enum(value, mapping, out);
}

bool online_granularity(int value, strategy::InvocationGranularity &out) {
  static constexpr std::array mapping{
      strategy::InvocationGranularity::OneInstance,
      strategy::InvocationGranularity::SelectedBatch,
      strategy::InvocationGranularity::CompleteCurrentPass,
      strategy::InvocationGranularity::CanonicalApplication};
  return online_enum(value, mapping, out);
}

bool online_work_unit(int value, strategy::WorkUnit &out) {
  static constexpr std::array mapping{
      strategy::WorkUnit::Applications, strategy::WorkUnit::BveTicks,
      strategy::WorkUnit::Propagations};
  return online_enum(value, mapping, out);
}

bool online_rule_work_budget(int mode, uint64_t amount,
                             strategy::RuleWorkBudget &out) {
  switch (mode) {
  case TACTIX_ONLINE_RULE_BUDGET_INHERIT:
    if (amount)
      return false;
    out = {strategy::RuleWorkBudgetMode::Inherit, 0};
    return true;
  case TACTIX_ONLINE_RULE_BUDGET_UNLIMITED:
    if (amount)
      return false;
    out = {strategy::RuleWorkBudgetMode::Unlimited, 0};
    return true;
  case TACTIX_ONLINE_RULE_BUDGET_BOUNDED:
    out = {strategy::RuleWorkBudgetMode::Bounded, amount};
    return true;
  default:
    return false;
  }
}

bool online_setting_override(int mode, strategy::SettingOverride &out) {
  static constexpr std::array mapping{
      strategy::SettingOverride::Inherit, strategy::SettingOverride::Disable,
      strategy::SettingOverride::Enable};
  return online_enum(mode, mapping, out);
}

// Whether an int C tag lies in [lo, hi].
template <class Tag> bool within(Tag value, int lo, int hi) {
  static_assert(std::is_same_v<Tag, int>);
  return value >= lo && value <= hi;
}

bool setting_mode(int mode) {
  return within(mode, TACTIX_ONLINE_SETTING_INHERIT, TACTIX_ONLINE_SETTING_ENABLE);
}

// An explicit DISABLE/ENABLE replaces the converted default; INHERIT keeps it.
void apply_setting(int mode, bool &target) {
  if (mode != TACTIX_ONLINE_SETTING_INHERIT)
    target = mode == TACTIX_ONLINE_SETTING_ENABLE;
}

// A choice tag other than INHERIT (0) replaces the converted default with the
// enumerator one below it.
template <class Choice> void apply_choice(int tag, Choice &target) {
  if (tag)
    target = static_cast<Choice>(tag - 1);
}

// A nonzero C value replaces the converted default; zero keeps it.
template <class Target, class Source>
void assign_if_nonzero(Target &target, Source source) {
  if (source)
    target = source;
}

// Whether a C array argument is well formed: a nonnegative count, with a
// pointer whenever the count is nonzero.
template <class Element, class Count>
bool c_array(const Element *elements, Count count) {
  static_assert(std::is_same_v<Count, int>);
  return count >= 0 && (!count || elements);
}

// The internal literal of an external literal: INVALID_LIT for 0, INT32_MIN
// or one the kernel does not know.
Lit internal_literal(const Kernel &kernel, int external) {
  if (!external || external == INT32_MIN)
    return INVALID_LIT;
  return kernel_internalize(kernel, external);
}

// Appends the internal literals of `count` external literals; false at the
// first one internal_literal() rejects. Reserves `count` (exact for the empty
// targets every caller passes; never an exact regrowth on repeated appends).
bool append_internal_literals(const Kernel &kernel, const int *externals,
                              int count, std::vector<Lit> &target) {
  target.reserve(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i) {
    const Lit literal = internal_literal(kernel, externals[i]);
    if (literal == INVALID_LIT)
      return false;
    target.push_back(literal);
  }
  return true;
}

#define TACTIX_DECODE_COPY(c, t) target.t = source.c;
#define TACTIX_DECODE_NONZERO(c, t) assign_if_nonzero(target.t, source.c);
#define TACTIX_DECODE_SETTING(c, t) apply_setting(source.c, target.t);
#define TACTIX_DECODE_CHOICE(c, t) apply_choice(source.c, target.t);
#define TACTIX_DECODE_CAST(c, t) target.t = static_cast<decltype(target.t)>(source.c);
#define TACTIX_DECODE_INVERT(c, t) target.t = source.c == 0;
#define TACTIX_DECODE_FIELD(kind, c, t, ...) TACTIX_DECODE_##kind(c, t)
// Converts the table's fields of C `source` into typed `target`.
#define TACTIX_DECODE_TABLE(TABLE)                                             \
  [](auto &target, const auto &source) { TABLE(TACTIX_DECODE_FIELD) }

// A converted family is installed only when its typed limits are valid.
template <class Parameters>
bool accept_valid(strategy::InprocessParameters &target,
                  Parameters parameters) {
  if (!parameters.valid())
    return false;
  target = std::move(parameters);
  return true;
}

// A family whose C fields are all table rows converts from its defaults
// without a validity check.
template <class Parameters, class Source, class Decode>
bool accept_table(strategy::InprocessParameters &target, const Source &source,
                  Decode decode) {
  Parameters parameters{};
  decode(parameters, source);
  target = std::move(parameters);
  return true;
}

// A family whose C mirror shares its field list converts field by field.
template <class Parameters, class Source>
bool accept_copied(strategy::InprocessParameters &target,
                   const Source &source) {
  Parameters parameters;
  strategy::copy_parameter_fields<Parameters>(parameters, source);
  return accept_valid(target, std::move(parameters));
}

bool online_graph_symmetry_parameters(const tactix_online_sr_parameters &p,
                                      GraphSymmetryParameters &graph) {
  if (!within(p.symmetry_fixing_mode, TACTIX_ONLINE_SYMMETRY_STABILIZER_ONLY,
              TACTIX_ONLINE_SYMMETRY_STABILIZER_THEN_GENERATORS) ||
      !within(p.symmetry_generator_order, TACTIX_ONLINE_SYMMETRY_ORDER_CANONICAL,
              TACTIX_ONLINE_SYMMETRY_ORDER_SEEDED) ||
      !within(p.symmetry_clause_order, TACTIX_ONLINE_SYMMETRY_ORDER_CANONICAL,
              TACTIX_ONLINE_SYMMETRY_ORDER_SEEDED) ||
      !within(p.symmetry_literal_order, TACTIX_ONLINE_SYMMETRY_ORDER_CANONICAL,
              TACTIX_ONLINE_SYMMETRY_ORDER_SEEDED) ||
      !within(p.symmetry_clause_scope, TACTIX_ONLINE_SYMMETRY_CLAUSES_UNIQUE_LITERALS,
              TACTIX_ONLINE_SYMMETRY_CLAUSES_ALL) ||
      !within(p.symmetry_pair_orientation, TACTIX_ONLINE_SYMMETRY_PAIR_CANONICAL,
              TACTIX_ONLINE_SYMMETRY_PAIR_SEEDED) ||
      !within(p.symmetry_binary_graph_mode, TACTIX_ONLINE_SYMMETRY_BINARY_GRAPH_INHERIT,
              TACTIX_ONLINE_SYMMETRY_BINARY_GRAPH_AUTOMATIC) ||
      !within(p.symmetry_clause_selection, TACTIX_ONLINE_SYMMETRY_CLAUSE_SELECTION_INHERIT,
              TACTIX_ONLINE_SYMMETRY_CLAUSE_SELECTION_AMO_THEN_SHORTEST) ||
      !within(p.symmetry_chain_mode, TACTIX_ONLINE_SYMMETRY_CHAIN_INHERIT,
              TACTIX_ONLINE_SYMMETRY_CHAIN_FIX_AND_CUT_RESIFT) ||
      !within(p.symmetry_nonforcing_cut_admission, TACTIX_ONLINE_SYMMETRY_CUT_ADMISSION_INHERIT,
              TACTIX_ONLINE_SYMMETRY_CUT_ADMISSION_REQUIRE_COMPOUND_PROGRESS) ||
      !within(p.symmetry_cut_point, TACTIX_ONLINE_SYMMETRY_CUT_POINT_INHERIT,
              TACTIX_ONLINE_SYMMETRY_CUT_POINT_LARGEST_ORBIT_LAST) ||
      !setting_mode(p.symmetry_negation_fixing_first_mode) ||
      !setting_mode(p.symmetry_first_literal_fix_anchor_mode) ||
      !within(p.symmetry_base_selection, TACTIX_ONLINE_SYMMETRY_BASE_INHERIT,
              TACTIX_ONLINE_SYMMETRY_BASE_FIRST_SHORTEST_THEN_FORWARD_REMAINDER) ||
      !setting_mode(p.symmetry_direct_generator_involutions_mode) ||
      !setting_mode(p.symmetry_decompose_mode) ||
      !setting_mode(p.symmetry_prefer_depth_first_mode) ||
      !setting_mode(p.symmetry_strong_certification_mode) ||
      !setting_mode(p.symmetry_pointwise_root_stabilizer_mode) ||
      !setting_mode(p.symmetry_factor_support_components_mode) ||
      !setting_mode(p.symmetry_preserve_detector_order_mode) ||
      !setting_mode(p.symmetry_use_structured_generators_mode) ||
      !setting_mode(p.symmetry_stabilize_structured_variables_mode) ||
      !within(p.symmetry_structured_scope, TACTIX_ONLINE_SYMMETRY_STRUCTURED_SCOPE_INHERIT,
              TACTIX_ONLINE_SYMMETRY_STRUCTURED_SCOPE_AXIS_ANCHORS))
    return false;
  TACTIX_DECODE_TABLE(TACTIX_GRAPH_SYMMETRY_FIELDS)(graph, p);
  graph.clause_scope =
      p.symmetry_clause_scope == TACTIX_ONLINE_SYMMETRY_CLAUSES_ALL
          ? SymmetryClauseScope::All
          : SymmetryClauseScope::UniqueLiteralsOnly;
  return true;
}

// The orbitopal producer's fields of an SR profile, validated and converted.
bool online_orbitopal_parameters(const tactix_online_sr_parameters &p,
                                 SubstitutionRedundancyParameters &sr) {
  if (!within(p.orbitopal_orientation, TACTIX_ONLINE_ORBITOPAL_ROWS,
              TACTIX_ONLINE_ORBITOPAL_BOTH) ||
      !within(p.orbitopal_column_order, TACTIX_ONLINE_ORBITOPAL_ORDER_CANONICAL,
              TACTIX_ONLINE_ORBITOPAL_ORDER_COOCCURRENCE_BOUNDED_GREEDY_CLIQUE) ||
      !within(p.orbitopal_completion, TACTIX_ONLINE_ORBITOPAL_COMPLETION_MATRIX_ONLY,
              TACTIX_ONLINE_ORBITOPAL_COMPLETION_INDIVIDUALIZED_GRAPH) ||
      !within(p.orbitopal_discovery_order,
              TACTIX_ONLINE_ORBITOPAL_DISCOVERY_REFINEMENT_THEN_UNIQUE_LITERAL,
              TACTIX_ONLINE_ORBITOPAL_DISCOVERY_UNIQUE_LITERAL_ONLY) ||
      !within(p.orbitopal_row_orbit_source,
              TACTIX_ONLINE_ORBITOPAL_ROW_ORBITS_DETECTED_GENERATORS,
              TACTIX_ONLINE_ORBITOPAL_ROW_ORBITS_REFINEMENT_CELLS) ||
      !setting_mode(p.orbitopal_unique_literal_amo_mode) ||
      !setting_mode(p.orbitopal_generator_fallback_mode) ||
      !setting_mode(p.orbitopal_refinement_mode) ||
      !setting_mode(p.orbitopal_progress_feedback_mode) ||
      !setting_mode(p.orbitopal_base_probe_filter_mode))
    return false;
  TACTIX_DECODE_TABLE(TACTIX_ORBITOPAL_FIELDS)(sr, p);
  if (p.orbitopal_refinement_mode == TACTIX_ONLINE_SETTING_DISABLE)
    sr.maximum_orbitopal_refinement_orbits = 0;
  else if (p.orbitopal_refinement_mode == TACTIX_ONLINE_SETTING_ENABLE)
    sr.maximum_orbitopal_refinement_orbits =
        p.maximum_orbitopal_refinement_orbits;
  return true;
}

bool online_parameters(const tactix_online_parameters &source,
                       strategy::InprocessParameters &target) {
  switch (source.kind) {
  case TACTIX_ONLINE_PARAMETERS_INHERIT:
    target = std::monostate{};
    return true;
  case TACTIX_ONLINE_PARAMETERS_BVE: {
    const tactix_online_bve_parameters &p = source.value.bve;
    if (!within(p.candidate_scope, TACTIX_ONLINE_BVE_CANDIDATES_ALL,
                TACTIX_ONLINE_BVE_CANDIDATES_QUERY_PURE_CLOSURE))
      return false;
    strategy::BveParameters converted;
    TACTIX_DECODE_TABLE(TACTIX_BVE_FIELDS)(converted, p);
    converted.resolvent_count_limit =
        p.resolvent_count_limit ? p.resolvent_count_limit : UINT32_MAX;
    target = converted;
    return true;
  }
  case TACTIX_ONLINE_PARAMETERS_SUBSUME: {
    const tactix_online_subsume_parameters &p = source.value.subsume;
    target = strategy::SubsumeForwardParameters{
        p.clause_size_limit, p.large_occurrence_limit,
        p.binary_occurrence_limit};
    return true;
  }
  case TACTIX_ONLINE_PARAMETERS_STRENGTHEN: {
    const tactix_online_strengthen_parameters &p = source.value.strengthen;
    target = strategy::StrengthenParameters{p.clause_size_limit,
                                            p.occurrence_limit};
    return true;
  }
  case TACTIX_ONLINE_PARAMETERS_PARITY_CONSEQUENCE: {
    const auto &p = source.value.parity_consequence;
    if (p.descending != 0 && p.descending != 1) return false;
    strategy::ParityConsequenceParameters converted{
        p.maximum_clauses, p.maximum_groups, p.selection_work,
        p.intermediate_width, p.source_count, p.output_width,
        p.descending != 0, p.maximum_proof_additions,
        p.maximum_tree_variables, p.consequence};
    return accept_valid(target, converted);
  }
  case TACTIX_ONLINE_PARAMETERS_AFFINE_CONSEQUENCE: {
    const auto &p = source.value.affine_consequence;
    strategy::AffineConsequenceParameters converted;
    strategy::copy_parameter_fields<strategy::AffineImageFields>(converted, p);
    strategy::copy_parameter_fields<strategy::AffineBasisFields>(converted, p);
    converted.consequence = p.consequence;
    if (!p.semantics ||
        p.semantics == TACTIX_ONLINE_AFFINE_CONSEQUENCE_SELECTED_V1)
      converted.semantics =
          strategy::AffineConsequenceSemantics::SelectedConsequenceV1;
    else if (p.semantics ==
             TACTIX_ONLINE_AFFINE_CONSEQUENCE_CERTIFIED_BASIS_V2)
      converted.semantics =
          strategy::AffineConsequenceSemantics::CertifiedBasisV2;
    else
      return false;
    return accept_valid(target, converted);
  }
  case TACTIX_ONLINE_PARAMETERS_EXACT_COVER_EXTENSION:
    return accept_copied<strategy::ExactCoverExtensionParameters>(
        target, source.value.exact_cover_extension);
  case TACTIX_ONLINE_PARAMETERS_INDEPENDENT_SET_COVER:
    return accept_copied<strategy::IndependentSetCoverParameters>(
        target, source.value.independent_set_cover);
  case TACTIX_ONLINE_PARAMETERS_SEMANTIC_VARIABLE_ADVICE:
    return accept_copied<strategy::SemanticVariableAdviceParameters>(
        target, source.value.semantic_variable_advice);
  case TACTIX_ONLINE_PARAMETERS_GF3_AFFINE_CONSEQUENCE:
    return accept_copied<strategy::Gf3AffineConsequenceParameters>(
        target, source.value.gf3_affine_consequence);
  case TACTIX_ONLINE_PARAMETERS_DIRECT_CSP_SUPPORT: {
    const auto &p = source.value.direct_csp_support;
    if (p.allow_extension != 0 && p.allow_extension != 1) return false;
    return accept_copied<strategy::DirectCspSupportParameters>(target, p);
  }
  case TACTIX_ONLINE_PARAMETERS_NARY_CSP_EQUALITY:
    return accept_copied<strategy::NaryCspEqualityParameters>(
        target, source.value.nary_csp_equality);
  case TACTIX_ONLINE_PARAMETERS_NARY_CSP_EQUALITY_AMO:
    return accept_copied<strategy::NaryCspEqualityAmoParameters>(
        target, source.value.nary_csp_equality_amo);
  case TACTIX_ONLINE_PARAMETERS_DIRECT_PHP_REFUTATION:
    return accept_copied<strategy::DirectPhpRefutationParameters>(
        target, source.value.direct_php_refutation);
  case TACTIX_ONLINE_PARAMETERS_GF3_GAUSSIAN_CONSEQUENCE:
    return accept_copied<strategy::Gf3GaussianConsequenceParameters>(
        target, source.value.gf3_gaussian_consequence);
  case TACTIX_ONLINE_PARAMETERS_GF3_GENERAL_ROW_CONSEQUENCE:
    return accept_copied<strategy::Gf3GeneralRowConsequenceParameters>(
        target, source.value.gf3_general_row_consequence);
  case TACTIX_ONLINE_PARAMETERS_TSEITIN_CYCLE_BREAKING:
    return accept_copied<strategy::TseitinCycleBreakingParameters>(
        target, source.value.tseitin_cycle_breaking);
  case TACTIX_ONLINE_PARAMETERS_CONGRUENCE: {
    const tactix_online_congruence_parameters &p = source.value.congruence;
    if (p.gate_count_limit > std::numeric_limits<size_t>::max() ||
        !within(p.binary_watch_order, TACTIX_CONGRUENCE_CANONICAL_WATCH_ORDER,
                TACTIX_CONGRUENCE_PRESERVE_WATCH_ORDER))
      return false;
    target = strategy::CongruenceParameters{
        p.and_arity_limit, static_cast<size_t>(p.gate_count_limit),
        p.xor_arity_limit,
        static_cast<strategy::CongruenceBinaryWatchOrder>(p.binary_watch_order)};
    return true;
  }
  case TACTIX_ONLINE_PARAMETERS_INSTANTIATE:
    return accept_table<strategy::InstantiateParameters>(
        target, source.value.instantiate,
        TACTIX_DECODE_TABLE(TACTIX_INSTANTIATE_FIELDS));
  case TACTIX_ONLINE_PARAMETERS_BACKBONE: {
    const tactix_online_backbone_parameters &p = source.value.backbone;
    target = strategy::BackboneParameters{p.initial_rounds,
                                          p.maximum_rounds};
    return true;
  }
  case TACTIX_ONLINE_PARAMETERS_SWEEP:
    return accept_table<strategy::SweepParameters>(
        target, source.value.sweep, TACTIX_DECODE_TABLE(TACTIX_SWEEP_FIELDS));
  case TACTIX_ONLINE_PARAMETERS_VIVIFY: {
    const tactix_online_vivify_parameters &p = source.value.vivify;
    if (p.scope > UINT8_MAX)
      return false;
    target = strategy::VivifyParameters{
        static_cast<uint8_t>(p.scope), p.flush != 0,
        p.irredundant_sort_ratio, p.band != 0, p.band_budget, p.band_offset};
    return true;
  }
  case TACTIX_ONLINE_PARAMETERS_ANALYZE:
    return accept_table<strategy::AnalyzeParameters>(
        target, source.value.analyze, TACTIX_DECODE_TABLE(TACTIX_ANALYZE_FIELDS));
  case TACTIX_ONLINE_PARAMETERS_BCE:
    target = strategy::BceParameters{source.value.bce.occurrence_limit,
                                     source.value.bce.preserve_query != 0};
    return true;
  case TACTIX_ONLINE_PARAMETERS_TERNARY:
    target = strategy::TernaryParameters{
        source.value.ternary.occurrence_limit,
        source.value.ternary.maximum_add_percent};
    return true;
  case TACTIX_ONLINE_PARAMETERS_FACTOR_FX: {
    const auto &p = source.value.factor_fx;
    if (p.gates > UINT8_MAX || p.scope > uint32_t(FxClauseScope::All))
      return false;
    strategy::FactorParameters profile;
    TACTIX_DECODE_TABLE(TACTIX_FACTOR_FIELDS)(profile, p.factor);
    profile.fx = true;
    profile.fx_options = {p.maximum_clause_size, p.minimum_reduction,
                         static_cast<uint8_t>(p.gates),
                         static_cast<FxClauseScope>(p.scope)};
    if (!profile.valid()) return false;
    target = profile;
    return true;
  }
  case TACTIX_ONLINE_PARAMETERS_FACTOR:
    return accept_table<strategy::FactorParameters>(
        target, source.value.factor, TACTIX_DECODE_TABLE(TACTIX_FACTOR_FIELDS));
  case TACTIX_ONLINE_PARAMETERS_SUBSTITUTE:
    target = strategy::SubstituteParameters{
        source.value.substitute.max_rounds,
        source.value.substitute.round_effort_ceiling != 0};
    return true;
  case TACTIX_ONLINE_PARAMETERS_REDUCE: {
    const tactix_online_reduce_parameters &source_reduce =
        source.value.reduce;
    if (!setting_mode(source_reduce.tier_protection_mode) ||
        !setting_mode(source_reduce.compact_collection_mode) ||
        !setting_mode(source_reduce.reduction_bookkeeping_mode))
      return false;
    strategy::ReduceParameters reduce;
    TACTIX_DECODE_TABLE(TACTIX_REDUCE_FIELDS)(reduce, source_reduce);
    if (source_reduce.victim_denominator) {
      reduce.victim_numerator = source_reduce.victim_numerator;
      reduce.victim_denominator = source_reduce.victim_denominator;
    }
    target = reduce;
    return true;
  }
  case TACTIX_ONLINE_PARAMETERS_WALK: {
    const tactix_online_walk_parameters &source_walk = source.value.walk;
    if (!c_array(source_walk.score_curve, source_walk.score_curve_count) ||
        !setting_mode(source_walk.aspiration_mode))
      return false;
    strategy::WalkParameters walk;
    TACTIX_DECODE_TABLE(TACTIX_WALK_FIELDS)(walk, source_walk);
    if (source_walk.smoothing_denominator) {
      walk.smoothing_old_numerator = source_walk.smoothing_old_numerator;
      walk.smoothing_denominator = source_walk.smoothing_denominator;
    }
    if (source_walk.score_curve_count) {
      walk.score_curve.clear();
      walk.score_curve.reserve(
          static_cast<size_t>(source_walk.score_curve_count));
      for (int i = 0; i < source_walk.score_curve_count; ++i)
        walk.score_curve.push_back(
            {source_walk.score_curve[i].average_clause_size_milli,
             source_walk.score_curve[i].break_base_milli});
    }
    target = std::move(walk);
    return true;
  }
  case TACTIX_ONLINE_PARAMETERS_REORDER:
    return accept_table<strategy::ReorderParameters>(
        target, source.value.reorder, TACTIX_DECODE_TABLE(TACTIX_REORDER_FIELDS));
  case TACTIX_ONLINE_PARAMETERS_PARITY_MODEL:
    return accept_table<strategy::ParityModelParameters>(
        target, source.value.parity_model,
        TACTIX_DECODE_TABLE(TACTIX_PARITY_MODEL_FIELDS));
  case TACTIX_ONLINE_PARAMETERS_ONEHOT_MODEL:
    return accept_table<strategy::OnehotModelParameters>(
        target, source.value.onehot_model,
        TACTIX_DECODE_TABLE(TACTIX_ONEHOT_MODEL_FIELDS));
  case TACTIX_ONLINE_PARAMETERS_BALANCED_SIGNATURE_MODEL:
    return accept_copied<strategy::BalancedSignatureModelParameters>(
        target, source.value.balanced_signature_model);
  case TACTIX_ONLINE_PARAMETERS_FERMAT_MODEL:
    return accept_copied<strategy::FermatModelParameters>(
        target, source.value.fermat_model);
  case TACTIX_ONLINE_PARAMETERS_LOOKUP_CIRCUIT_MODEL:
    return accept_copied<strategy::LookupCircuitModelParameters>(
        target, source.value.lookup_circuit_model);
  case TACTIX_ONLINE_PARAMETERS_SIMON_MODEL:
    return accept_copied<strategy::SimonModelParameters>(
        target, source.value.simon_model);
  case TACTIX_ONLINE_PARAMETERS_STCONN_PROOF:
    return accept_copied<strategy::StconnProofParameters>(
        target, source.value.stconn_proof);
  case TACTIX_ONLINE_PARAMETERS_SIGNED_CARDINALITY_PROOF:
    return accept_copied<strategy::SignedCardinalityProofParameters>(
        target, source.value.signed_cardinality_proof);
  case TACTIX_ONLINE_PARAMETERS_EXACT_COVER_MODEL:
    return accept_copied<strategy::ExactCoverModelParameters>(
        target, source.value.exact_cover_model);
  case TACTIX_ONLINE_PARAMETERS_INDEPENDENT_SET_MODEL:
    return accept_copied<strategy::IndependentSetModelParameters>(
        target, source.value.independent_set_model);
  case TACTIX_ONLINE_PARAMETERS_RAMSEY_STARTUP: {
    const auto &p = source.value.ramsey_startup;
    strategy::RamseyStartupParameters ramsey{p.recognition_clauses,
        p.recognition_variables, p.recognition_pair_cells, p.recognition_work,
        p.certificate_work, p.maximum_nodes, p.maximum_additions, p.maximum_external_extent};
    return accept_valid(target, ramsey);
  }
  case TACTIX_ONLINE_PARAMETERS_GRAPH_LABELING: {
    const auto &p = source.value.graph_labeling;
    strategy::GraphLabelingParameters graph;
    TACTIX_DECODE_TABLE(TACTIX_GRAPH_LABELING_FIELDS)(graph, p);
    static_assert(TACTIX_GRAPH_STAGES == strategy::GRAPH_LABELING_STAGES);
    std::copy(std::begin(p.work), std::end(p.work), graph.work.begin());
    return accept_valid(target, graph);
  }
  case TACTIX_ONLINE_PARAMETERS_AFFINE_MODEL: {
    const auto &p = source.value.affine_model;
    if (!c_array(p.projection, p.projection_count) ||
        !c_array(p.scopes, p.scope_count) ||
        !within(p.projection_mode, TACTIX_ONLINE_AFFINE_BOUNDARY,
                TACTIX_ONLINE_AFFINE_EXPLICIT) ||
        !within(p.automatic_negated, 0, 1) || !within(p.shuffle_first, 0, 1) ||
        !within(p.free_phase, 0, 1) || !within(p.residual_phase, 0, 1))
      return false;
    strategy::AffineModelParameters a;
    TACTIX_DECODE_TABLE(TACTIX_AFFINE_MODEL_FIELDS)(a, p);
    if(p.projection_count) a.projection.assign(p.projection,p.projection+p.projection_count);
    a.scopes.clear();
    for(int i=0;i<p.scope_count;++i) {
      const auto &scope=p.scopes[i];
      a.scopes.push_back({scope.left_size,scope.left_weight,scope.right_weight,scope.total_weight});
    }
    return accept_valid(target, std::move(a));
  }
  case TACTIX_ONLINE_PARAMETERS_SUBSTITUTION_REDUNDANCY: {
    const tactix_online_sr_parameters &p =
        source.value.substitution_redundancy;
    if (!within(p.producer, TACTIX_ONLINE_SR_EXPLICIT_ONLY,
                TACTIX_ONLINE_SR_GRAPH_SYMMETRY))
      return false;
    SubstitutionRedundancyParameters sr;
    sr.maximum_validation_ticks = p.maximum_validation_ticks;
    sr.producer = static_cast<SubstitutionRedundancyProducer>(p.producer);
    if (!setting_mode(p.complete_profile_mode))
      return false;
    const bool complete = p.complete_profile_mode == TACTIX_ONLINE_SETTING_ENABLE;
    if (complete) {
      if (!online_orbitopal_parameters(p, sr) ||
          !online_graph_symmetry_parameters(p, sr.graph_symmetry))
        return false;
      sr.maximum_detection_ticks = p.maximum_detection_ticks;
      sr.maximum_general_candidates_per_advance =
          p.maximum_general_candidates_per_advance;
    } else if (sr.producer == SubstitutionRedundancyProducer::Orbitopal) {
      if (!online_orbitopal_parameters(p, sr))
        return false;
      sr.maximum_detection_ticks = p.maximum_detection_ticks;
      if (sr.orbitopal_completion ==
              OrbitopalCompletion::IndividualizedGraphCompletion &&
          !online_graph_symmetry_parameters(p, sr.graph_symmetry))
        return false;
    } else if (sr.producer ==
               SubstitutionRedundancyProducer::GeneralComplete) {
      sr.maximum_general_candidates_per_advance =
          p.maximum_general_candidates_per_advance;
    } else if (sr.producer ==
               SubstitutionRedundancyProducer::GraphSymmetry) {
      if (!online_graph_symmetry_parameters(p, sr.graph_symmetry))
        return false;
      sr.maximum_detection_ticks = p.maximum_detection_ticks;
    }
    target = sr;
    return true;
  }
  default:
    return false;
  }
}

#undef TACTIX_DECODE_TABLE
#undef TACTIX_DECODE_FIELD
#undef TACTIX_DECODE_INVERT
#undef TACTIX_DECODE_CAST
#undef TACTIX_DECODE_CHOICE
#undef TACTIX_DECODE_SETTING
#undef TACTIX_DECODE_NONZERO
#undef TACTIX_DECODE_COPY

// A persistent affine profile: in-range tags, a converted basis, valid limits.
bool online_affine_matrix(
    const tactix_online_affine_matrix_initialize_parameters &p,
    strategy::AffineMatrixInitializeParameters &profile) {
  if (p.admission < 1 || p.admission > 2 || p.operation < 1 ||
      p.operation > 10)
    return false;
  tactix_online_parameters encoded{};
  encoded.kind = TACTIX_ONLINE_PARAMETERS_AFFINE_CONSEQUENCE;
  encoded.value.affine_consequence = p.basis;
  strategy::InprocessParameters basis;
  if (!online_parameters(encoded, basis) ||
      !std::holds_alternative<strategy::AffineConsequenceParameters>(basis))
    return false;
  profile.basis = std::get<strategy::AffineConsequenceParameters>(basis);
  profile.admission =
      static_cast<strategy::AffineMatrixInitializeParameters::Admission>(p.admission);
  profile.operation =
      static_cast<strategy::AffineMatrixInitializeParameters::Operation>(p.operation);
  profile.maximum_retained_bytes = p.maximum_retained_bytes;
  profile.maximum_deferred_deletions = p.maximum_deferred_deletions;
  profile.maximum_deferred_literal_work = p.maximum_deferred_literal_work;
  return profile.valid();
}

// A step's common fields: rule, typed profile, scheduling and factor grids.
bool convert_common(const tactix_online_step &in, const Kernel &kernel,
                    strategy::OnlineInvocation &out) {
  const auto &rules = tactix_rules();
  if (in.rule_id < 0 || in.rule_id >= static_cast<int>(rules.size()) ||
      !c_array(in.instances, in.instance_count) ||
      !c_array(in.factor_grids, in.factor_grid_count))
    return false;
  out.id = in.step_id;
  out.rule = rules[static_cast<size_t>(in.rule_id)].name;
  if (!online_parameters(in.parameters, out.parameters) ||
      !online_granularity(in.granularity, out.granularity) ||
      !online_repeat(in.repeat_mode, in.repeat_limit, out.repeat) ||
      !online_post_application(in.post_application, out.post_application) ||
      !online_rule_work_budget(in.rule_budget_mode, in.rule_budget,
                               out.rule_work_budget) ||
      !online_setting_override(in.touch_filter_mode,
                               out.material.touch_filter) ||
      !online_setting_override(in.likely_kept_redundant_mode,
                               out.material.likely_kept_redundant) ||
      !online_work_unit(in.work_unit, out.work_unit))
    return false;
  if (in.instance_count)
    out.instances.assign(in.instances, in.instances + in.instance_count);
  for (int g = 0; g < in.factor_grid_count; ++g) {
    const tactix_online_factor_grid &source_grid = in.factor_grids[g];
    if (!c_array(source_grid.factors, source_grid.factor_count) ||
        !c_array(source_grid.remainders, source_grid.remainder_count))
      return false;
    FactorGrid grid;
    if (!append_internal_literals(kernel, source_grid.factors,
                                  source_grid.factor_count, grid.factors))
      return false;
    grid.remainders.reserve(static_cast<size_t>(source_grid.remainder_count));
    for (int r = 0; r < source_grid.remainder_count; ++r) {
      const tactix_online_factor_remainder &source_remainder =
          source_grid.remainders[r];
      if (!c_array(source_remainder.literals, source_remainder.literal_count))
        return false;
      std::vector<Lit> remainder;
      if (!append_internal_literals(kernel, source_remainder.literals,
                                    source_remainder.literal_count, remainder))
        return false;
      grid.remainders.push_back(std::move(remainder));
    }
    out.factor_grids.push_back(std::move(grid));
  }
  out.budget = in.budget_unlimited ? strategy::WorkLimit::unlimited()
                                   : strategy::WorkLimit::bounded(in.budget);
  return true;
}

// Each convert_* converts one group of a step's payload fields.
bool convert_sr(const tactix_online_step &in, const Kernel &kernel,
            strategy::OnlineInvocation &out) {
  if (!c_array(in.sr_instances, in.sr_instance_count))
    return false;
  out.substitution_redundancy_instances.reserve(
      static_cast<size_t>(in.sr_instance_count));
  for (int j = 0; j < in.sr_instance_count; ++j) {
    const tactix_online_sr_instance &input = in.sr_instances[j];
    if (!c_array(input.clause, input.clause_count) ||
        !c_array(input.witness, input.witness_count) ||
        !c_array(input.substitution, input.substitution_count))
      return false;
    SubstitutionRedundancyInstance output;
    if (!append_internal_literals(kernel, input.clause, input.clause_count,
                                  output.clause) ||
        !append_internal_literals(kernel, input.witness, input.witness_count,
                                  output.witness))
      return false;
    output.substitution.reserve(static_cast<size_t>(input.substitution_count));
    for (int k = 0; k < input.substitution_count; ++k) {
      const Lit from =
          internal_literal(kernel, input.substitution[k].source_literal);
      const Lit to =
          internal_literal(kernel, input.substitution[k].target_literal);
      if (from == INVALID_LIT || to == INVALID_LIT)
        return false;
      output.substitution.emplace_back(from, to);
    }
    out.substitution_redundancy_instances.push_back(std::move(output));
  }
  return true;
}

bool convert_condition(const tactix_online_step &in, const Kernel &kernel,
            strategy::OnlineInvocation &out) {
  if (!c_array(in.condition_instances, in.condition_instance_count))
    return false;
  out.condition_instances.reserve(
      static_cast<size_t>(in.condition_instance_count));
  for (int j = 0; j < in.condition_instance_count; ++j) {
    const tactix_online_condition_instance &input = in.condition_instances[j];
    if (!c_array(input.clause, input.clause_count) ||
        !c_array(input.witness, input.witness_count))
      return false;
    ConditionInstance output;
    output.clause.reserve(static_cast<size_t>(input.clause_count));
    output.witness.reserve(static_cast<size_t>(input.witness_count));
    for (int k = 0; k < input.clause_count; ++k) {
      // External identities: an earlier online step may compact variables
      // before this instance is selected.
      if (internal_literal(kernel, input.clause[k]) == INVALID_LIT)
        return false;
      output.clause.push_back(internalize(input.clause[k]));
    }
    for (int k = 0; k < input.witness_count; ++k) {
      const int external = input.witness[k];
      if (!external || external == INT32_MIN)
        return false;
      const Lit literal = internalize(external);
      if (var_of(literal) >= kernel.external_to_internal.size())
        return false;
      output.witness.push_back(literal);
    }
    out.condition_instances.push_back(std::move(output));
  }
  return true;
}

bool convert_independent_set_cover(const tactix_online_step &in, const Kernel &kernel,
            strategy::OnlineInvocation &out) {
  if (!c_array(in.independent_set_cover_instances,
               in.independent_set_cover_instance_count))
    return false;
  out.independent_set_cover_instances.reserve(
      static_cast<size_t>(in.independent_set_cover_instance_count));
  for (int j = 0; j < in.independent_set_cover_instance_count; ++j) {
    const tactix_online_independent_set_cover_instance &input =
        in.independent_set_cover_instances[j];
    if (input.vertex_count < 2 || !input.vertices)
      return false;
    std::vector<uint32_t> cover;
    cover.reserve(static_cast<size_t>(input.vertex_count));
    uint32_t previous = 0;
    for (int k = 0; k < input.vertex_count; ++k) {
      const uint32_t external = input.vertices[k];
      if (!external || external > static_cast<uint32_t>(INT32_MAX) ||
          external <= previous ||
          kernel_internalize(kernel, static_cast<int>(external)) ==
              INVALID_LIT)
        return false;
      cover.push_back(external);
      previous = external;
    }
    out.independent_set_cover_instances.push_back(std::move(cover));
  }
  return true;
}

template <class Element, class Valid>
bool copy_online_int32_values(const Element *source, int count,
                              std::vector<int32_t> &target, bool reserve,
                              Valid valid) {
  if (!c_array(source, count)) return false;
  if (reserve) target.reserve(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i) {
    const int64_t value = source[i];
    if (value < INT32_MIN || value > INT32_MAX ||
        !valid(static_cast<int32_t>(value)))
      return false;
    target.push_back(static_cast<int32_t>(value));
  }
  return true;
}

bool copy_online_int32_values(const int *source, int count,
                              std::vector<int32_t> &target, bool reserve) {
  return copy_online_int32_values(source, count, target, reserve,
                                  [](int32_t) { return true; });
}

// An external literal: nonzero and negatable.
bool nonzero_literal(int32_t literal) {
  return literal && literal != INT32_MIN;
}

bool positive_variable(int32_t variable) { return variable > 0; }

bool copy_online_nary_domains(
    const tactix_online_nary_csp_domain *source, int count,
    std::vector<std::vector<int32_t>> &target, bool reserve) {
  if (!c_array(source, count)) return false;
  if (reserve) target.reserve(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i) {
    std::vector<int32_t> values;
    if (!copy_online_int32_values(source[i].values, source[i].value_count,
                                  values, reserve))
      return false;
    target.push_back(std::move(values));
  }
  return true;
}

bool copy_online_identity(const char *source, uint64_t maximum_bytes,
                          std::string &target) {
  const size_t maximum = static_cast<size_t>(std::min<uint64_t>(
      maximum_bytes, std::numeric_limits<size_t>::max() - 1));
  const size_t length = strnlen(source, maximum + 1);
  if (length > maximum) return false;
  target.assign(source, length);
  return true;
}

// Copies the opaque identity of each of `count` instances, bounded by the
// identity limit of the step's `Parameters`; a step with other parameters
// rejects any instance.
template <class Parameters, class Instance>
bool copy_identity_instances(const Instance *instances, int count,
                             const strategy::InprocessParameters &parameters,
                             std::vector<std::string> &output) {
  if (!c_array(instances, count)) return false;
  output.reserve(static_cast<size_t>(count));
  for (int j = 0; j < count; ++j) {
    const char *identity = instances[j].identity;
    if (!identity) return false;
    const auto *p = std::get_if<Parameters>(&parameters);
    if (!p) return false;
    std::string copied;
    if (!copy_online_identity(identity, p->maximum_identity_bytes, copied))
      return false;
    output.push_back(std::move(copied));
  }
  return true;
}

bool convert_gf3_affine_and_csp_support(const tactix_online_step &in, const Kernel &,
            strategy::OnlineInvocation &out) {
  if (!c_array(in.gf3_affine_instances, in.gf3_affine_instance_count) ||
      !c_array(in.direct_csp_support_instances,
               in.direct_csp_support_instance_count))
    return false;
  out.gf3_affine_instances.reserve(
      static_cast<size_t>(in.gf3_affine_instance_count));
  for (int j = 0; j < in.gf3_affine_instance_count; ++j)
    out.gf3_affine_instances.push_back(
        {in.gf3_affine_instances[j].first_equation,
         in.gf3_affine_instances[j].second_equation});
  out.direct_csp_support_instances.reserve(
      static_cast<size_t>(in.direct_csp_support_instance_count));
  for (int j = 0; j < in.direct_csp_support_instance_count; ++j) {
    const auto &input = in.direct_csp_support_instances[j];
    DirectCspSupportActionSelection output;
    if (!copy_online_int32_values(input.left_values, input.left_value_count,
                                  output.left_values, true) ||
        !copy_online_int32_values(input.right_values, input.right_value_count,
                                  output.right_values, true))
      return false;
    output.selected_left_value = input.selected_left_value;
    out.direct_csp_support_instances.push_back(std::move(output));
  }
  return true;
}

bool convert_gf3_gaussian(const tactix_online_step &in, const Kernel &,
            strategy::OnlineInvocation &out) {
  return copy_identity_instances<strategy::Gf3GaussianConsequenceParameters>(
      in.gf3_gaussian_instances, in.gf3_gaussian_instance_count,
      out.parameters, out.gf3_gaussian_instances);
}

bool convert_tseitin_cycle(const tactix_online_step &in, const Kernel &,
            strategy::OnlineInvocation &out) {
  return in.tseitin_cycle_instance_count <= 1 &&
         copy_identity_instances<strategy::TseitinCycleBreakingParameters>(
             in.tseitin_cycle_instances, in.tseitin_cycle_instance_count,
             out.parameters, out.tseitin_cycle_instances);
}

bool convert_affine_basis(const tactix_online_step &in, const Kernel &,
            strategy::OnlineInvocation &out) {
  const auto *parameters =
      std::get_if<strategy::AffineConsequenceParameters>(&out.parameters);
  if (!c_array(in.affine_basis_instances, in.affine_basis_instance_count) ||
      (in.affine_basis_instance_count &&
       (!parameters ||
        parameters->semantics !=
            strategy::AffineConsequenceSemantics::CertifiedBasisV2)) ||
      (parameters && static_cast<uint64_t>(in.affine_basis_instance_count) >
                         parameters->maximum_session_keys))
    return false;
  auto &output = out.affine_basis_instances;
  output.reserve(static_cast<size_t>(in.affine_basis_instance_count));
  for (int row = 0; row < in.affine_basis_instance_count; ++row) {
    const auto &input = in.affine_basis_instances[row];
    if (!within(input.kind, TACTIX_ONLINE_AFFINE_ROW_CONTRADICTION,
                TACTIX_ONLINE_AFFINE_ROW_EXTENDED))
      return false;
    const bool extended = input.kind == TACTIX_ONLINE_AFFINE_ROW_EXTENDED;
    if (!c_array(input.variables, input.variable_count) ||
        !c_array(input.source_equation_ordinals,
                 input.source_equation_ordinal_count) ||
        !c_array(input.source_equations, input.source_equation_count) ||
        static_cast<uint64_t>(input.variable_count) >
            (extended ? parameters->basis_maximum_intermediate_width
                      : parameters->basis_maximum_direct_width) ||
        static_cast<uint64_t>(input.source_equation_ordinal_count) >
            parameters->basis_maximum_sources ||
        input.source_equation_count != input.source_equation_ordinal_count)
      return false;
    AffineBasisRowSelection selection;
    selection.owner_version = input.owner_version;
    selection.elimination_profile = input.elimination_profile;
    selection.kind =
        static_cast<affine_semantic_extension::BasisRowKind>(input.kind);
    if (input.rhs != 0 && input.rhs != 1) return false;
    selection.rhs = input.rhs;
    if (!copy_online_int32_values(input.variables, input.variable_count,
                                  selection.variables, true,
                                  positive_variable))
      return false;
    selection.source_equation_ordinals.reserve(
        static_cast<size_t>(input.source_equation_ordinal_count));
    for (int j = 0; j < input.source_equation_ordinal_count; ++j) {
      const uint64_t ordinal = input.source_equation_ordinals[j];
      if (ordinal > SIZE_MAX) return false;
      selection.source_equation_ordinals.push_back(
          static_cast<size_t>(ordinal));
    }
    uint64_t source_clauses = 0, source_literals = 0;
    selection.source_equations.reserve(
        static_cast<size_t>(input.source_equation_count));
    for (int e = 0; e < input.source_equation_count; ++e) {
      const auto &source = input.source_equations[e];
      if (source.variable_count <= 0 ||
          !c_array(source.premises, source.premise_count) ||
          !source.variables ||
          static_cast<uint64_t>(source.variable_count) >
              parameters->maximum_arity ||
          static_cast<uint64_t>(source.premise_count) >
              parameters->maximum_patterns ||
          static_cast<uint64_t>(source.premise_count) >
              parameters->maximum_clauses -
                  std::min(source_clauses, parameters->maximum_clauses) ||
          (source.rhs != 0 && source.rhs != 1))
        return false;
      AffineBasisEquationIdentity equation;
      equation.rhs = source.rhs;
      if (!copy_online_int32_values(source.variables, source.variable_count,
                                    equation.variables, true,
                                    positive_variable))
        return false;
      source_clauses += static_cast<uint64_t>(source.premise_count);
      equation.premises.reserve(static_cast<size_t>(source.premise_count));
      for (int p = 0; p < source.premise_count; ++p) {
        const auto &source_premise = source.premises[p];
        if (!c_array(source_premise.clause, source_premise.clause_count) ||
            source_premise.clause_count != source.variable_count ||
            static_cast<uint64_t>(source_premise.clause_count) >
                parameters->maximum_snapshot_literals -
                    std::min(source_literals,
                             parameters->maximum_snapshot_literals))
          return false;
        AffineBasisSourceIdentity premise;
        premise.native_clause_id = source_premise.native_clause_id;
        if (!copy_online_int32_values(
                source_premise.clause, source_premise.clause_count,
                premise.clause, true,
                [](int32_t literal) { return literal != 0; }))
          return false;
        source_literals += static_cast<uint64_t>(source_premise.clause_count);
        equation.premises.push_back(std::move(premise));
      }
      selection.source_equations.push_back(std::move(equation));
    }
    if (!affine_basis_row_selection_within_limits(
            selection, strategy::action_limits(*parameters)))
      return false;
    output.push_back(std::move(selection));
  }
  return true;
}

bool convert_nary_csp_equality(const tactix_online_step &in, const Kernel &,
            strategy::OnlineInvocation &out) {
  if (!c_array(in.nary_csp_equality_instances,
               in.nary_csp_equality_instance_count))
    return false;
  auto &output = out.nary_csp_equality_instances;
  output.reserve(static_cast<size_t>(in.nary_csp_equality_instance_count));
  for (int j = 0; j < in.nary_csp_equality_instance_count; ++j) {
    const auto &input = in.nary_csp_equality_instances[j];
    NaryCspEqualityActionSelection selection;
    if (!copy_online_nary_domains(input.domains, input.domain_count,
                                  selection.domains, true))
      return false;
    selection.coordinates = {input.left_domain, input.right_domain,
                             input.residual_domain};
    if (!nary_csp_equality_action_selection_valid(selection)) return false;
    output.push_back(std::move(selection));
  }
  return true;
}

bool convert_gf3_general_row(const tactix_online_step &in, const Kernel &,
            strategy::OnlineInvocation &out) {
  if (!c_array(in.gf3_general_row_instances,
               in.gf3_general_row_instance_count))
    return false;
  auto &output = out.gf3_general_row_instances;
  output.reserve(static_cast<size_t>(in.gf3_general_row_instance_count));
  for (int j = 0; j < in.gf3_general_row_instance_count; ++j) {
    const auto &input = in.gf3_general_row_instances[j];
    if (!input.identity) return false;
    const auto *parameters =
        std::get_if<strategy::Gf3GeneralRowConsequenceParameters>(
            &out.parameters);
    if (!parameters) return false;
    Gf3GeneralRowActionSelection selection{input.outcome, input.tuple, {}};
    if (!copy_online_identity(input.identity,
                              parameters->gaussian.maximum_identity_bytes,
                              selection.identity) ||
        !gf3_general_row_action_selection_valid(selection))
      return false;
    output.push_back(std::move(selection));
  }
  return true;
}

bool convert_nary_csp_equality_amo(const tactix_online_step &in, const Kernel &,
            strategy::OnlineInvocation &out) {
  if (!c_array(in.nary_csp_equality_amo_instances,
               in.nary_csp_equality_amo_instance_count))
    return false;
  for (int j = 0; j < in.nary_csp_equality_amo_instance_count; ++j) {
    const auto &input = in.nary_csp_equality_amo_instances[j];
    NaryCspEqualityAmoSelection selection;
    if (!copy_online_nary_domains(input.domains, input.domain_count,
                                  selection.domains, false) ||
        !nary_csp_equality_amo_selection_valid(selection))
      return false;
    out.nary_csp_equality_amo_instances.push_back(std::move(selection));
  }
  return true;
}

bool convert_walk_profile(const tactix_online_step &in, const Kernel &,
            strategy::OnlineInvocation &out) {
  const auto &profile = in.walk_profile;
  if (!profile.objective && !profile.admission && !profile.preparation_budget)
    return true;
  auto *walk = std::get_if<strategy::WalkParameters>(&out.parameters);
  if (!walk || out.rule != "Walk") return false;
  walk->objective =
      static_cast<strategy::WalkParameters::Objective>(profile.objective);
  walk->admission =
      static_cast<strategy::WalkParameters::Admission>(profile.admission);
  walk->preparation_budget = profile.preparation_budget;
  return walk->valid();
}

bool convert_guarded_cover(const tactix_online_step &in, const Kernel &,
            strategy::OnlineInvocation &out) {
  if (in.direct_csp_profile == TACTIX_DIRECT_CSP_PROFILE_LEGACY)
    return !in.guarded_cover_instance_count && !in.guarded_cover_instances &&
           !strategy::any_parameter_field<
               strategy::DirectCspGuardedCoverParameters>(
               in.guarded_cover_parameters);
  if (in.direct_csp_profile != TACTIX_DIRECT_CSP_PROFILE_GUARDED_COVER_V2 ||
      out.rule != "DirectCspSupport" ||
      !std::holds_alternative<std::monostate>(out.parameters) ||
      !out.direct_csp_support_instances.empty())
    return false;
  strategy::DirectCspGuardedCoverParameters p;
  strategy::copy_parameter_fields<strategy::DirectCspGuardedCoverParameters>(
      p, in.guarded_cover_parameters);
  if (!p.valid() || in.guarded_cover_instance_count <= 0 ||
      !in.guarded_cover_instances ||
      static_cast<uint64_t>(in.guarded_cover_instance_count) >
          p.maximum_session_keys)
    return false;
  const auto copy_literals = [](const tactix_direct_csp_literal_array &src,
                                uint32_t maximum, std::vector<int32_t> &dst) {
    return static_cast<uint64_t>(src.count) <= maximum &&
           copy_online_int32_values(src.literals, src.count, dst, false,
                                    nonzero_literal);
  };
  for (int j = 0; j < in.guarded_cover_instance_count; ++j) {
    const auto &src = in.guarded_cover_instances[j];
    if (src.domain_count <= 0 ||
        static_cast<uint64_t>(src.domain_count) > p.maximum_domains ||
        !src.domains || !src.selected_values ||
        !c_array(src.exact_or, src.exact_or_count) ||
        static_cast<uint64_t>(src.exact_or_count) > p.maximum_or_definitions ||
        !c_array(src.blockers, src.blocker_count) ||
        static_cast<uint64_t>(src.blocker_count) > p.maximum_cover_literals)
      return false;
    DirectCspGuardedCoverActionSelection dst;
    for (int d = 0; d < src.domain_count; ++d) {
      dst.domains.emplace_back();
      if (!copy_literals(src.domains[d], p.maximum_domain_values,
                         dst.domains.back()) ||
          dst.domains.back().size() < 2 ||
          src.selected_values[d] >= dst.domains.back().size())
        return false;
      dst.selected_values.push_back(src.selected_values[d]);
    }
    if (!copy_literals(src.cover, p.maximum_cover_literals, dst.cover))
      return false;
    for (int o = 0; o < src.exact_or_count; ++o) {
      dst.exact_or.push_back({src.exact_or[o].output, {}});
      if (!nonzero_literal(src.exact_or[o].output) ||
          !copy_literals(src.exact_or[o].inputs, p.maximum_or_inputs,
                         dst.exact_or.back().inputs))
        return false;
    }
    for (int b = 0; b < src.blocker_count; ++b) {
      const auto &v = src.blockers[b];
      dst.blockers.push_back({v.literal, v.domain, v.value, v.or_definition});
    }
    out.direct_csp_guarded_cover_instances.push_back(std::move(dst));
  }
  out.parameters = p;
  return true;
}

bool convert_equality_transitivity(const tactix_online_step &in, const Kernel &,
            strategy::OnlineInvocation &out) {
  const auto &srcp = in.equality_transitivity_parameters;
  if (in.equality_transitivity_profile ==
      TACTIX_EQUALITY_TRANSITIVITY_PROFILE_LEGACY)
    return !in.equality_transitivity_instances &&
           !in.equality_transitivity_instance_count &&
           !strategy::any_parameter_field<
               strategy::NaryCspEqualityTransitivityParameters>(srcp);
  if (in.equality_transitivity_profile !=
          TACTIX_EQUALITY_TRANSITIVITY_PROFILE_EXACT ||
      out.rule != "NaryCspEqualityTransitivity" ||
      !std::holds_alternative<std::monostate>(out.parameters))
    return false;
  strategy::NaryCspEqualityTransitivityParameters p;
  strategy::copy_parameter_fields<
      strategy::NaryCspEqualityTransitivityParameters>(p, srcp);
  if (!p.valid() || in.equality_transitivity_instance_count <= 0 ||
      !in.equality_transitivity_instances ||
      uint64_t(in.equality_transitivity_instance_count) >
          p.maximum_session_keys)
    return false;
  const auto copy_domain = [&](const tactix_online_nary_csp_domain &d,
                               std::vector<int32_t> &values) {
    if (d.value_count < 2 || uint64_t(d.value_count) > p.maximum_domain_values ||
        !d.values)
      return false;
    return copy_online_int32_values(
        d.values, d.value_count, values, false, [&](int32_t value) {
          return value && value != INT32_MIN &&
                 uint64_t(value < 0 ? -value : value) <
                     p.maximum_external_extent;
        });
  };
  for (int j = 0; j < in.equality_transitivity_instance_count; ++j) {
    const auto &input = in.equality_transitivity_instances[j];
    NaryCspEqualityTransitivitySelection choice;
    for (size_t d = 0; d < 3; ++d) {
      if (!copy_domain(input.domains[d], choice.domains[d])) return false;
      const auto &e = input.equalities[d];
      if (e.domain_count != 3 || !e.domains) return false;
      auto &key = choice.equalities[d];
      key.first_equal_domain = e.left_domain;
      key.second_equal_domain = e.right_domain;
      key.residual_domain = e.residual_domain;
      for (size_t owner = 0; owner < 3; ++owner) {
        key.domains.emplace_back();
        if (!copy_domain(e.domains[owner], key.domains.back())) return false;
      }
      choice.equality_variables[d] = input.equality_variables[d];
      if (!choice.equality_variables[d] ||
          choice.equality_variables[d] >= p.maximum_external_extent)
        return false;
    }
    if (!nary_csp_equality_transitivity_selection_valid(choice)) return false;
    out.nary_csp_equality_transitivity_instances.push_back(std::move(choice));
  }
  out.parameters = p;
  return true;
}

bool convert_affine_matrix(const tactix_online_step &in, const Kernel &,
            strategy::OnlineInvocation &out) {
  const auto &p = in.affine_matrix;
  if (in.affine_matrix_profile == TACTIX_AFFINE_MATRIX_PROFILE_LEGACY) {
    // A truly empty extension: fields, not struct padding.
    const auto &b = p.basis;
    return !p.admission && !p.operation && !p.maximum_retained_bytes &&
           !p.maximum_deferred_deletions && !p.maximum_deferred_literal_work &&
           !strategy::any_parameter_field<strategy::AffineImageFields>(b) &&
           !b.consequence && !b.semantics &&
           !strategy::any_parameter_field<strategy::AffineBasisFields>(b);
  }
  if (in.affine_matrix_profile != TACTIX_AFFINE_MATRIX_PROFILE_PERSISTENT_V1 ||
      out.rule != "AffineMatrixInitialize" ||
      !std::holds_alternative<std::monostate>(out.parameters))
    return false;
  strategy::AffineMatrixInitializeParameters converted;
  if (!online_affine_matrix(p, converted)) return false;
  out.parameters = converted;
  return true;
}

bool convert_cardinality_search(const tactix_online_step &in, const Kernel &,
            strategy::OnlineInvocation &out) {
  const auto &p = in.cardinality_search;
  if (out.rule != "CardinalitySearch")
    return !in.cardinality_search_instance_count &&
           !in.cardinality_search_instances && !p.maximum_support_variables &&
           !p.maximum_constraints && !p.maximum_source_clauses &&
           !p.maximum_reason_width && !p.maximum_inspection_work &&
           !p.maximum_resolution_work && !p.maximum_proof_additions &&
           !p.maximum_proof_literals && !p.maximum_source_scan_work &&
           !p.maximum_arena_words && !p.maximum_journal_bytes;
  if (!std::holds_alternative<std::monostate>(out.parameters) ||
      in.cardinality_search_instance_count != 1 ||
      !in.cardinality_search_instances)
    return false;
  CardinalitySearchActionLimits limits;
  limits.inspection = {p.maximum_support_variables, p.maximum_constraints,
                       p.maximum_source_clauses, p.maximum_reason_width,
                       p.maximum_inspection_work};
  limits.resolution = {p.maximum_resolution_work, p.maximum_proof_additions,
                       p.maximum_proof_literals};
  limits.maximum_source_scan_work = p.maximum_source_scan_work;
  limits.maximum_arena_words = p.maximum_arena_words;
  limits.maximum_journal_bytes = p.maximum_journal_bytes;
  if (!limits.valid()) return false;
  const auto &instance = in.cardinality_search_instances[0];
  if (instance.bound_count <= 0 ||
      static_cast<uint32_t>(instance.bound_count) >
          limits.inspection.maximum_constraints ||
      !instance.bounds)
    return false;
  std::vector<CardinalitySearchBound> bounds;
  bounds.reserve(static_cast<size_t>(instance.bound_count));
  for (int b = 0; b < instance.bound_count; ++b) {
    const auto &source_bound = instance.bounds[b];
    if (source_bound.literal_count <= 0 ||
        static_cast<uint32_t>(source_bound.literal_count) >
            limits.inspection.maximum_support_variables ||
        !source_bound.literals)
      return false;
    CardinalitySearchBound bound;
    bound.lower = source_bound.lower;
    bound.upper = source_bound.upper;
    if (!copy_online_int32_values(source_bound.literals,
                                  source_bound.literal_count, bound.literals,
                                  true, nonzero_literal))
      return false;
    bounds.push_back(std::move(bound));
  }
  out.parameters = limits;
  out.cardinality_search_instances.push_back(std::move(bounds));
  return true;
}

// A step: its common fields, then each payload group in declaration order.
bool online_step(const tactix_online_step &in, const Kernel &kernel,
                 strategy::OnlineInvocation &out) {
  return convert_common(in, kernel, out) &&
         convert_sr(in, kernel, out) &&
         convert_condition(in, kernel, out) &&
         convert_independent_set_cover(in, kernel, out) &&
         convert_gf3_affine_and_csp_support(in, kernel, out) &&
         convert_gf3_gaussian(in, kernel, out) &&
         convert_tseitin_cycle(in, kernel, out) &&
         convert_affine_basis(in, kernel, out) &&
         convert_nary_csp_equality(in, kernel, out) &&
         convert_gf3_general_row(in, kernel, out) &&
         convert_nary_csp_equality_amo(in, kernel, out) &&
         convert_walk_profile(in, kernel, out) &&
         convert_guarded_cover(in, kernel, out) &&
         convert_equality_transitivity(in, kernel, out) &&
         convert_affine_matrix(in, kernel, out) &&
         convert_cardinality_search(in, kernel, out);
}

bool online_program(const tactix_online_program &source, const Kernel &kernel,
                    strategy::OnlineInprocessProgram &target) {
  if (!c_array(source.steps, source.step_count) ||
      !online_repeat(source.repeat_mode, source.repeat_limit, target.repeat))
    return false;
  target.sequence.clear();
  target.sequence.reserve(static_cast<size_t>(source.step_count));
  for (int i = 0; i < source.step_count; ++i) {
    strategy::OnlineInvocation out;
    if (!online_step(source.steps[i], kernel, out)) return false;
    target.sequence.push_back(std::move(out));
  }
  return strategy::validate_online_strategy_program(target);
}

void online_result(const strategy::InvocationResult &source,
                   tactix_online_result &target) {
  target.status = static_cast<int>(source.status);
  target.rule_result = static_cast<int>(source.rule_result);
  target.budget_status = static_cast<int>(source.budget_status);
  target.work_unit = static_cast<int>(source.work_unit);
  target.work = source.work;
  target.applications = source.applications;
  target.step_id = source.step_id;
  target.rule_id = source.rule_id;
  target.instance = source.instance;
  target.made_rule_progress = source.made_rule_progress;
  target.selection_complete = source.selection_complete;
  target.before_arena_generation = source.before.arena_generation;
  target.before_touch_epoch = source.before.touch_epoch;
  target.after_arena_generation = source.after.arena_generation;
  target.after_touch_epoch = source.after.touch_epoch;
  target.before_strategy_epoch = source.before.strategy_epoch;
  target.after_strategy_epoch = source.after.strategy_epoch;
  target.configuration_revision = source.configuration_revision;
}

#ifndef NDEBUG
static bool search_step(const RuleVTable &r) {
  return r.tier == RuleTier::Micro &&
         (r.guard == propagate_guard || r.guard == decide_guard ||
          r.guard == analyze_guard);
}

// Classify before dispatch. A sequence can skip empty steps, so the last
// reported rule alone cannot rule out a restart or a watch rebuild.
template <class Executor>
static const RuleVTable *single_search_step(const Executor &executor) {
  if constexpr (std::is_same_v<Executor, strategy::OnlineStrategyExecutor>) {
    const auto &steps = executor.program().sequence;
    if (steps.size() == 1 && steps[0].post_application == strategy::PostApplication::None &&
        std::holds_alternative<std::monostate>(steps[0].parameters)) {
      const int id = tactix_rule_id(steps[0].rule.c_str());
      if (id >= 0 && search_step(tactix_rules()[id])) return &tactix_rules()[id];
    }
  }
  return nullptr;
}
#endif

// A plain online search step shares the direct rule's checks. Direct
// Decide and Propagate omit the rule. Always check the trail, reasons
// and propagation completeness. Audit watch structure at
// roots, terminal states, dense steps and all other rule boundaries.
static void check_rule_boundary(const Kernel &k, const RuleVTable *rule = nullptr) {
#ifndef NDEBUG
  static const bool exhaustive = [] {
    const char *value = std::getenv("TACTIX_CHECK_EXHAUSTIVE");
    return value && !std::strcmp(value, "1");
  }();
  if (!exhaustive && (!rule || search_step(*rule)) && k.level && !k.dense &&
      !k.inconsistent && !has_sat_assignment(k)) {
    kernel_check_search_invariants(k);
    return;
  }
#else
  (void)rule;
#endif
  kernel_check_invariants(k);
}

template <class Executor>
bool advance_online(tactix_solver *s, Executor &executor,
                    strategy::InvocationResult &advanced,
                    strategy::Allowance *discovery = nullptr,
                    strategy::DiscoveryFeedbackPolicy feedback = {}) {
  input_complete(s);
#ifndef NDEBUG
  const auto *core = single_search_step(executor);
  if (!core && s->kernel.level) kernel_check_invariants(s->kernel);
#endif
  // Every online continuation uses the same publication/certification path.
  (void)apply_published(s, [&] {
    advanced = executor.advance(s->kernel, s->query_stop, discovery, feedback);
    return advanced.rule_result;
  });
#ifndef NDEBUG
  // A rejected projected model only backtracks to root. It does not
  // reconnect watches, and the root return gets a full audit.
  if (core && advanced.applications == 1 && advanced.rule_id == core->id)
    check_rule_boundary(s->kernel, core);
  else
#endif
    kernel_check_invariants(s->kernel);
  if (advanced.status == strategy::InvocationStatus::Sat) prepare_external_model(s);
  if (advanced.status == strategy::InvocationStatus::Unsat) certify_unsat(s);
  if (s->query_owner) s->query_owner->drain_learned(s->query_ticket, s->query_stop);
  if (s->query_owner && (advanced.status == strategy::InvocationStatus::Sat ||
                        advanced.status == strategy::InvocationStatus::Unsat) &&
      !result_code(s, advanced.rule_result)) {
    const bool rejected_model = advanced.status == strategy::InvocationStatus::Sat &&
        s->query_status == session::QuerySolveStatus::Complete;
    advanced.status = strategy::InvocationStatus::NoChange;
    advanced.rule_result = ApplyResult::NoOp;
    return rejected_model;
  }
  return false;
}

// The executor mode a TACTIX_ONLINE_RECONFIGURE_* value names.
bool online_reconfigure_mode(int mode, strategy::ReconfigureMode &out) {
  if (mode != TACTIX_ONLINE_RECONFIGURE_RESET &&
      mode != TACTIX_ONLINE_RECONFIGURE_RETAIN_BUDGETS)
    return false;
  out = mode == TACTIX_ONLINE_RECONFIGURE_RETAIN_BUDGETS
            ? strategy::ReconfigureMode::RetainMatchingStepBudgets
            : strategy::ReconfigureMode::ResetRuntime;
  return true;
}

int configure_online_program(tactix_solver *solver, const tactix_online_program *source,
                             uint64_t revision, int reconfigure_mode) {
  strategy::ReconfigureMode mode;
  if (!solver || !source || !online_reconfigure_mode(reconfigure_mode, mode))
    return -1;
  strategy::OnlineInprocessProgram program;
  if (!online_program(*source, solver->kernel, program))
    return -1;
  std::unique_ptr<strategy::OnlineInprocessExecutor> replacement;
  strategy::OnlineInprocessExecutor *executor = solver->online.get();
  if (!executor) {
    replacement = std::make_unique<strategy::OnlineInprocessExecutor>();
    executor = replacement.get();
  }
  if (!executor->configure(program, revision, mode))
    return -1;
  if (replacement)
    solver->online = std::move(replacement);
  // A rejected request must not close the C input stream. Conversion and
  // executor validation only read the stable external-to-internal map;
  // finish_input retires unused variables but does not remap those literals.
  input_complete(solver);
  return 0;
}

// The rule a public entry point names: registered, unretired and admitted by
// its guard. `rejected` is the caller's own argument check, made before the
// guard runs.
const RuleVTable *guarded_rule(tactix_solver *s, int rule_id,
                               bool rejected = false) {
  input_complete(s);
  const auto &rules = tactix_rules();
  if (rule_id < 0 || rule_id >= static_cast<int>(rules.size()) ||
      rejected)
    return nullptr;
  const RuleVTable &r = rules[rule_id];
#ifndef NDEBUG
  // Catch a damaged watch before a restart or rebuild can hide it.
  if (s->kernel.level && !search_step(r))
    kernel_check_invariants(s->kernel);
#endif
  return rule_guard(r, s->kernel) ? &r : nullptr;
}

int public_rule_instances(Kernel &k,
                          uint32_t (*enumerate)(Kernel &, uint64_t *, uint32_t),
                          uint64_t *out, int cap) {
  if (!enumerate) { // no uint64 choice; X5 has a separate structured tuple
    if (cap >= 1)
      out[0] = INSTANCE_CANONICAL;
    return cap >= 1 ? 1 : 0;
  }
  return static_cast<int>(enumerate(k, out, static_cast<uint32_t>(cap)));
}

// tactix_retier_schedule mirrors RetierSchedule field for field.
struct RetierScheduleFields {};
template <class Schedule, class Visitor>
auto visit_parameter_fields(strategy::FieldsOf<RetierScheduleFields>,
                            Schedule &s, Visitor visit) {
  return visit(s.enabled, s.next_conflicts, s.interval, s.max_interval,
               s.growth, s.tier1_default, s.tier2_default,
               s.tier1_relative_permille, s.tier2_relative_permille,
               s.tier1_by_mode[0], s.tier1_by_mode[1], s.tier2_by_mode[0],
               s.tier2_by_mode[1]);
}

} // namespace

namespace tactix::api_detail {
bool advance_structured_stage(void *opaque, strategy::InvocationResult &result,
                              uint64_t ticks_per_generator, uint64_t hard_limit) {
  auto *solver=static_cast<::tactix_solver *>(opaque);
  if (!solver->structured_stage) return false;
  (void)advance_online(solver, *solver->structured_stage, result,
      solver->sr_discovery.get(),
      strategy::DiscoveryFeedbackPolicy{ticks_per_generator, hard_limit});
  return true;
}
}

extern "C" {

tactix_solver *tactix_init(void) { return new tactix_solver(); }

void tactix_release(tactix_solver *s) {
  if(s && s->query_owner) {s->query_status=session::QuerySolveStatus::InvalidState;return;}
  delete s;
}
int tactix_bind_structural_provenance(tactix_solver *s, FILE *stream) {
  if (!s || (stream && std::ferror(stream))) return -1;
  s->kernel.structural_provenance = stream;
  external_state_change(s);
  return 0;
}

int tactix_discard_structural_provenance(tactix_solver *s) {
  if (!s) return -1;
  s->kernel.structural_provenance = StructuralJournal::discard();
  external_state_change(s);
  return 0;
}

static void attach_proof(tactix_solver *s) {
  s->kernel.proof = &s->proof;
  s->proof.bind_variable_map(&s->kernel.internal_to_external);
  s->proof.bind_external_variable_map(&s->kernel.external_to_internal);
}

// The CLI's ingestion into a fresh session. finish_input runs exactly once, in
// parse_dimacs or below, so the session's own boundary is marked closed.
int tactix_read_dimacs(tactix_solver *s, FILE *in) {
  if (!s || !in || s->input_completed || !s->scratch.empty() ||
      s->kernel.nvars || s->kernel.next_clause_id)
    return -1;
  // N2: a session with no proof takes the search of a session with one.
  if (!s->pending_input_proof && !s->proof.open_nowhere())
    return -1;
  s->pending_input_proof = false;
  attach_proof(s);
  const char *err = parse_dimacs(in, s->kernel);
  // A malformed stream stops before the input closes, and its partial formula can
  // already be refuted: the proof needs that empty clause.
  if (err)
    finish_input(s->kernel);
  s->input_completed = true;
  external_state_change(s);
  return err ? -1 : 0;
}

int tactix_add_checked(tactix_solver *s, int lit) {
  // finish_input retires absent variables and fixes proof input ids; a later
  // clause would desynchronize the live population and the certificate input.
  if (s->input_completed)
    return -1;
  if (lit == 0) {
    ingest_clause(s->kernel, s->scratch);
    s->scratch.clear();
  } else {
    s->scratch.push_back(internalize(lit));
  }
  external_state_change(s);
  return 0;
}

void tactix_add(tactix_solver *s, int lit) {
  if (tactix_add_checked(s, lit) != 0)
    std::abort();
}

// The C API has no end of file: the input is complete at the first call that
// reasons about it, so every entry point that could consume a derived id goes
// through here first. Idempotent. Later clauses are outside the contract.
static void input_complete(tactix_solver *s) {
  if (s->input_completed)
    return;
  // N2: tactix_add imports with no writer in every session, and the proof attaches
  // here by replaying the input, so no session's ids or root view depend on it.
  if (!s->pending_input_proof && !s->proof.open_nowhere())
    std::abort();
  attach_replayed_input_proof(s->kernel, s->proof);
  s->pending_input_proof = false;
  finish_input(s->kernel);
  s->input_completed = true;
}

int tactix_proof(tactix_solver *s, const char *path, int format) {
  if (s->input_completed || s->pending_input_proof)
    return -1;
  // See TACTIX_PROOF_* in tactix.h. Every format takes the same search, on the streaming-PBP writer (N2).
  bool opened;
  switch (format) {
  case 3:
    opened = s->proof.open(path, ProofFormat::DsrBinary);
    break;
  case 4:
    opened = s->proof.open(path, ProofFormat::DsrAscii);
    break;
  case 6:
    opened = s->proof.open(path, ProofFormat::PbpStreaming);
    break;
  case 7:
    opened = s->proof.open_automatic(path, true);
    break;
  default:
    return -1; // includes the retired values; public values are never reused
  }
  if (!opened)
    return -1;
  s->pending_input_proof = true;
  external_state_change(s);
  return 0;
}

const char *tactix_proof_route(tactix_solver *s) {
  if (!s || s->proof.nowhere() || (!s->kernel.proof && !s->pending_input_proof))
    return nullptr;
  return s->proof.verification_route();
}

int tactix_read_strategy_state(tactix_solver *s, tactix_strategy_state *out) {
  if (!s || !out) return -1;
  const auto &k = s->kernel;
  *out = {k.arena_generation, k.touch_epoch, k.strategy_epoch, k.trail.size(),
      k.stats.sr_applied, k.stats.sr_unique_literal_amo_binaries,
      k.stats.sr_nonforcing_cuts_declined, k.stats.sr_post_amo_nonhelper_applied,
      k.stats.sr_post_amo_graph_root_units,
      kernel_stop_requested(k, s->query_stop) ||
          (s->query_owner && s->query_owner->termination_requested()) ? 1 : 0,
      static_cast<int>(s->query_status)};
  return 0;
}

int tactix_defer_startup_state(tactix_solver *s) {
  if (!s || s->input_completed || s->kernel.nvars || s->kernel.h != &s->heuristics)
    return -1;
  s->kernel.h = nullptr;
  s->kernel.saved_phases = nullptr;
  kernel_defer_cold_state(s->kernel);
  return 0;
}

int tactix_set_default_option(tactix_solver *s, const char *name, const char *value) {
  if (!s || set_strategy_option(s->default_options, name, value))
    return -1;
  s->strategy_configuration.reset();
  return 0;
}

void tactix_set_bve_gates(tactix_solver *s, unsigned mask) {
  s->kernel.bve_gate_mask = mask;
  external_state_change(s);
}

// Kernel configuration setters: plain writes to config fields (kernel.hpp
// documents each field's soundness class), with no guard interaction.
void tactix_set_bve_bound(tactix_solver *s, unsigned bound) {
  s->kernel.bve_bound = bound;
  external_state_change(s);
}
void tactix_set_factor_bound(tactix_solver *s, unsigned bound) {
  s->kernel.factor_bound = bound;
  external_state_change(s);
}
void tactix_set_factor_composite(tactix_solver *s, int on) {
  s->kernel.factor_composite = on != 0;
  external_state_change(s);
}
void tactix_set_work_budget(tactix_solver *s, uint64_t budget) {
  s->kernel.work_budget = budget;
  external_state_change(s);
}
void tactix_set_subsume_limits(tactix_solver *s, uint32_t clause_size,
                               uint32_t large_occurrences,
                               uint32_t binary_occurrences) {
  s->kernel.subsume_forward_parameters = {
      clause_size, large_occurrences, binary_occurrences};
  external_state_change(s);
}
void tactix_set_strengthen_limits(tactix_solver *s, uint32_t clause_size,
                                  uint32_t occurrences) {
  s->kernel.strengthen_parameters = {clause_size, occurrences};
  external_state_change(s);
}
void tactix_set_analyze_minimize_depth(tactix_solver *s, uint32_t depth) {
  s->kernel.analyze_parameters.minimize_depth_limit = depth;
  external_state_change(s);
}
int tactix_set_congruence_limits(tactix_solver *s, uint32_t and_arity,
                                 uint64_t gate_count, uint32_t xor_arity) {
  strategy::CongruenceParameters parameters{
      and_arity, static_cast<size_t>(gate_count), xor_arity,
      s->kernel.congruence_parameters.binary_watch_order};
  if (uint64_t{parameters.gate_count_limit} != gate_count ||
      !parameters.valid())
    return -1;
  s->kernel.congruence_parameters = parameters;
  external_state_change(s);
  return 0;
}
int tactix_set_congruence_watch_order(tactix_solver *s, int order) {
  if (order < TACTIX_CONGRUENCE_CANONICAL_WATCH_ORDER ||
      order > TACTIX_CONGRUENCE_PRESERVE_WATCH_ORDER)
    return -1;
  s->kernel.congruence_parameters.binary_watch_order =
      static_cast<strategy::CongruenceBinaryWatchOrder>(order);
  external_state_change(s);
  return 0;
}
void tactix_set_instantiate_limits(tactix_solver *s,
                                   uint32_t minimum_clause_size,
                                   uint32_t occurrence_limit,
                                   uint32_t minimum_unassigned,
                                   int include_redundant) {
  s->kernel.instantiate_parameters.minimum_clause_size = minimum_clause_size;
  s->kernel.instantiate_parameters.occurrence_limit = occurrence_limit;
  s->kernel.instantiate_parameters.minimum_unassigned = minimum_unassigned;
  s->kernel.instantiate_parameters.include_redundant = include_redundant != 0;
  external_state_change(s);
}
void tactix_set_instantiate_material_threshold(tactix_solver *s,
                                               uint32_t threshold) {
  s->kernel.instantiate_parameters.new_material_threshold = threshold;
  external_state_change(s);
}
void tactix_set_backbone_round_limits(tactix_solver *s,
                                      uint32_t initial_rounds,
                                      uint32_t maximum_rounds) {
  s->kernel.backbone_parameters = {initial_rounds, maximum_rounds};
  external_state_change(s);
}
// Every band Vivify implements is settable (N1); an out-of-range scope leaves
// the pose untouched (tests/test_vivify_n1.cpp).
void tactix_set_vivify_scope(tactix_solver *s, unsigned scope) {
  if (scope <= 5) {
    s->kernel.vivify_scope = static_cast<uint8_t>(scope);
    external_state_change(s);
  }
}

int tactix_set_vivify_parameters(tactix_solver *s, unsigned scope, int flush,
                                 uint32_t irredundant_sort_ratio) {
  strategy::VivifyParameters parameters{static_cast<uint8_t>(scope), flush != 0,
                                        irredundant_sort_ratio};
  if (scope > 5 || !parameters.valid())
    return -1;
  s->kernel.vivify_scope = parameters.scope;
  s->kernel.vivify_flush = parameters.flush;
  s->kernel.vivify_irredundant_sort_ratio =
      parameters.irredundant_sort_ratio;
  external_state_change(s);
  return 0;
}

namespace {
int leave_phase(tactix_solver *s);
}

// tactix_solve's bracket around a DefaultPolicy run: input completion, exit
// from an open inprocessing phase, the session's settings, then publication.
static int run_default_policy(tactix_solver *s, const std::function<int()> &run) {
  input_complete(s);
#ifndef NDEBUG
  // Check a partial search before the policy can restart or rebuild.
  if (s->kernel.level) kernel_check_invariants(s->kernel);
#endif
  // Search runs outside the inprocessing phase bracket.
  if (s->phase.open()) {
    Kernel &k = s->kernel;
    const bool terminal_probe = !s->phase.eliminate() &&
        !s->phase.occurrences_open() && k.large_watches_connected && has_sat_assignment(k);
    if (s->contexts.size() != s->phase_contexts || k.conflict_valid ||
        k.pending.valid || k.probing.recording || (k.level && !terminal_probe) ||
        (k.dense && (!s->phase.occurrences_open() || k.dense != &s->phase_occurrences)) ||
        (k.affine_matrix_search_session &&
         k.affine_matrix_search_session->has_deferred_reason()))
      return 0;
    // Eliminate already disconnected large watches at entry. Complete its
    // ordinary exit even if the caller never opened the occurrence session.
    if (!s->phase.occurrences_open() &&
        (s->phase.eliminate() || !k.large_watches_connected ||
         (!k.inconsistent && !has_sat_assignment(k))))
      s->phase.open_occurrences(k, s->phase_occurrences);
    if (s->phase.occurrences_open()) (void)leave_phase(s);
    else s->phase.exit_terminal(s->kernel);
  }
  int r;
  {
    ScopedStrategySettings settings(&s->default_options);
    std::string error;
    if (!validate_strategy_options(error)) {
      std::fprintf(stderr, "c ERROR: %s\n", error.c_str());
      return 0;
    }
    const auto saved_gates = s->kernel.bve_gate_mask;
    s->kernel.bve_gate_mask = strategy_bve_gates(saved_gates);
    r = run();
    s->kernel.bve_gate_mask = saved_gates;
  }
  rule_journal_flush();
  external_state_change(s);
  if (r == 10)
    // A public solver can be solved again. Replay of ρ belongs in the
    // external model cache only: writing its repaired values into the live
    // assignment would desynchronize values from trail/reasons and make the
    // next solve start from a state that no longer models the live clauses.
    prepare_external_model(s);
  if (r == 20)
    certify_unsat(s);
  return r;
}

int tactix_solve(tactix_solver *s) { return tactix_solve_planned(s, nullptr); }

int tactix_solve_planned(tactix_solver *s, const tactix_planner *planner) {
  if (!s || !tactix_planner_valid(planner)) return 0;
  return run_default_policy(s, [s, planner] {
    if (!s->query_owner) return default_solve(s->kernel, nullptr, s->regions.get(), planner, s);
    s->query_policy->set_planner(planner, s);
    const auto solved =
        s->query_policy->solve_query(*s->query_owner, s->query_stop, s->regions.get());
    s->query_policy->set_planner(nullptr);
    s->query_status = solved.status;
    return solved.result;
  });
}

int tactix_value(tactix_solver *s, int elit) {
  if(s->query_owner) {
    if(!elit || elit==INT32_MIN)return 0;
    if(!s->query_owner->kernel(s->query_ticket))return 0;
    // Reads do not propose partial assignments as models. Explicit SAT
    // candidates already have a checked cache, including rejected candidates.
    const bool cached=s->kernel.model_extended&&s->model_strategy_epoch==s->kernel.strategy_epoch;
    if(!cached&&(!has_sat_assignment(s->kernel)||
       s->query_owner->next_assumption(s->query_ticket).status!=session::AssumptionStatus::Ready))return 0;
    if(query_model(s)!=session::ModelStatus::Valid)return 0;
    const Lit literal=internalize(elit);
    if(var_of(literal)>=s->kernel.model_values.size()/2)return 0;
    const auto value=s->kernel.model_values[literal];
    return value>0?elit:value<0?-elit:0;
  }
  // Direct rule applications can report SAT without an intervening status
  // query. Preserve partial-value reads outside a terminal state.
  if (s->input_completed && has_sat_assignment(s->kernel))
    prepare_external_model(s);
  const Lit external = internalize(elit);
  if (var_of(external) >= kernel_num_output_vars(s->kernel))
    return -elit; // unmentioned variable: any value works
  const int8_t v = s->kernel.model_extended &&
                          s->model_strategy_epoch == s->kernel.strategy_epoch
                       ? s->kernel.model_values[external]
                       : kernel_external_value(s->kernel, external);
  return v > 0 ? elit : -elit;
}

int tactix_rule_count(void) {
  return static_cast<int>(tactix_rules().size());
}

const char *tactix_rule_name(int rule_id) {
  const auto &rules = tactix_rules();
  if (rule_id < 0 || rule_id >= static_cast<int>(rules.size()))
    return nullptr;
  return rules[rule_id].name;
}

int tactix_action_kind(int rule_id) {
  const auto &rules = tactix_rules();
  if (rule_id < 0 || rule_id >= static_cast<int>(rules.size()))
    return -1;
  return static_cast<int>(rules[rule_id].kind);
}

int tactix_rules_applicable(tactix_solver *s, int *out, int cap) {
  input_complete(s);
  const auto &rules = tactix_rules();
  int n = 0;
  for (size_t i = 0; i < rules.size() && n < cap; i++)
    if (rule_guard(rules[i], s->kernel))
      out[n++] = static_cast<int>(i);
  return n;
}

static int result_code(tactix_solver *solver, ApplyResult res) {
  if(solver->query_owner)
    solver->query_owner->drain_learned(solver->query_ticket, solver->query_stop);
  if(solver->query_owner && res==ApplyResult::Sat) {
    prepare_external_model(solver);
    return solver->query_status==session::QuerySolveStatus::Complete &&
        query_model(solver)==session::ModelStatus::Valid?10:0;
  }
  if(solver->query_owner && res==ApplyResult::Unsat)return tactix_status(solver);
  switch (res) {
  case ApplyResult::Ok:
    return 0;
  case ApplyResult::NoOp:
    return 1;
  case ApplyResult::Conflict:
    return 2;
  case ApplyResult::Sat:
    prepare_external_model(solver);
    return 10;
  case ApplyResult::Unsat:
    certify_unsat(solver);
    return 20;
  }
  return 1;
}

int tactix_apply(tactix_solver *s, int rule_id) {
  const RuleVTable *r = guarded_rule(s, rule_id);
  if (!r)
    return -1;
  const ApplyResult res =
      apply_published(s, [&] { return apply_rule(*r, s->kernel); });
  check_rule_boundary(s->kernel, r);
  return result_code(s, res);
}

int tactix_rule_instances(tactix_solver *s, int rule_id, uint64_t *out,
                          int cap) {
  const RuleVTable *r = guarded_rule(s, rule_id, cap < 0);
  return r ? public_rule_instances(s->kernel, r->instances, out, cap) : -1;
}

int tactix_apply_instance(tactix_solver *s, int rule_id, uint64_t instance) {
  const RuleVTable *r = guarded_rule(s, rule_id);
  if (!r)
    return -1;
  // A rule with no uint64 instance surface rejects a non-canonical payload
  // rather than run another action (tests/test_api_instances.c).
  if (!r->apply_instance && instance != INSTANCE_CANONICAL)
    return -1;
  const ApplyResult res = apply_published(s, [&] {
    if (instance == INSTANCE_CANONICAL || !r->apply_instance)
      return apply_rule(*r, s->kernel); // canonical (the only instance if no slot)
    return apply_rule_instance(*r, s->kernel, instance);
  });
  check_rule_boundary(s->kernel, r);
  return result_code(s, res);
}

int tactix_apply_startup_parity(tactix_solver *s, unsigned maximum_arity) {
  using Parameters = strategy::ParityModelParameters;
  if (!s || maximum_arity < 2 || maximum_arity > Parameters::REFUTATION_PB_MAXIMUM_ARITY)
    return -1;
  const RuleVTable *rule = guarded_rule(s, tactix_rule_id("Lucky"));
  if (!rule)
    return -1;
  Kernel &k = s->kernel;
  auto parameters = strategy::ParityModelParameters::from_kernel(k);
  parameters.refutation_maximum_arity = maximum_arity;
  const ApplyResult result = apply_published(s, [&] {
    strategy::ScopedRuleParameters scoped(k, parameters);
    return apply_rule_instance(*rule, k, TACTIX_LUCKY_STARTUP_PARITY);
  });
  kernel_check_invariants(k);
  return result_code(s, result);
}

namespace {
// Splits `count` zero-terminated groups of `literals`; false when malformed.
bool zero_terminated_groups(const int *literals, int count,
                            std::vector<std::vector<int32_t>> &groups) {
  if (!c_array(literals, count) || (count && literals[count - 1]))
    return false;
  std::vector<int32_t> group;
  for (int i = 0; i < count; ++i) {
    if (literals[i]) {
      group.push_back(literals[i]);
      continue;
    }
    if (group.empty())
      return false;
    groups.push_back(std::move(group));
    group.clear();
  }
  return true;
}
} // namespace

int tactix_apply_startup_matching(tactix_solver *s, const int *demands,
                                  int demand_literals, const int *pools,
                                  int pool_literals, const int *failed,
                                  int failed_count) {
  MatchingSelection selection;
  if (!s || !zero_terminated_groups(demands, demand_literals, selection.demands) ||
      !zero_terminated_groups(pools, pool_literals, selection.pools) ||
      !c_array(failed, failed_count))
    return -1;
  selection.failed.assign(failed, failed + failed_count);
  if (!guarded_rule(s, tactix_rule_id("Lucky")))
    return -1;
  Kernel &k = s->kernel;
  if (!count_preservation_guard(k))
    return 1;
  const ApplyResult result = apply_published(
      s, [&] { return matching_selection_apply(k, selection); });
  kernel_check_invariants(k);
  return result_code(s, result);
}

int tactix_apply_startup_parity_selection(tactix_solver *s, const int *variables,
                                          int variable_count) {
  std::vector<std::vector<int32_t>> sets;
  if (!s || !zero_terminated_groups(variables, variable_count, sets))
    return -1;
  if (!guarded_rule(s, tactix_rule_id("Lucky")))
    return -1;
  Kernel &k = s->kernel;
  if (!startup_parity_guard(k))
    return 1;
  const ApplyResult result =
      apply_published(s, [&] { return parity_selection_apply(k, sets); });
  kernel_check_invariants(k);
  return result_code(s, result);
}

int tactix_apply_startup_counter_cover(tactix_solver *s, const int *vertices,
                                       int vertex_count, const int *registers,
                                       int bound, const int *cliques,
                                       int clique_literals, const int *weights,
                                       int coverage) {
  CounterCover cover;
  if (!s || vertex_count < 3 || bound < 1 || coverage < 1 ||
      !c_array(vertices, vertex_count) ||
      !zero_terminated_groups(cliques, clique_literals, cover.cliques))
    return -1;
  const size_t rows = size_t(vertex_count) - 1, width = size_t(bound);
  if (!registers || (weights == nullptr && !cover.cliques.empty()))
    return -1;
  cover.vertices.assign(vertices, vertices + vertex_count);
  for (size_t i = 0; i < rows; ++i)
    cover.rows.emplace_back(registers + i * width, registers + (i + 1) * width);
  for (size_t at = 0; at < cover.cliques.size(); ++at) {
    if (weights[at] < 1)
      return -1;
    cover.weights.push_back(uint64_t(weights[at]));
  }
  cover.coverage = uint64_t(coverage);
  for (int32_t lit : cover.vertices)
    if (!lit || lit == INT32_MIN)
      return -1;
  for (const auto &row : cover.rows)
    for (int32_t lit : row)
      if (!lit || lit == INT32_MIN)
        return -1;
  if (!guarded_rule(s, tactix_rule_id("Lucky")))
    return -1;
  Kernel &k = s->kernel;
  if (!count_preservation_guard(k))
    return 1;
  const ApplyResult result =
      apply_published(s, [&] { return counter_cover_apply(k, cover); });
  kernel_check_invariants(k);
  return result_code(s, result);
}

int tactix_apply_condition(tactix_solver *s, const int *clause,
                           int clause_count, const int *witness,
                           int witness_count) {
  input_complete(s);
  if (!c_array(clause, clause_count) || !c_array(witness, witness_count))
    return -1;
  ConditionInstance instance;
  instance.witness.reserve(static_cast<size_t>(witness_count));
  if (!append_internal_literals(s->kernel, clause, clause_count,
                                instance.clause))
    return -1;
  for (int i = 0; i < witness_count; ++i) {
    const int external = witness[i];
    if (!external || external == INT32_MIN)
      return -1;
    instance.witness.push_back(internalize(external));
  }
  const RuleVTable &rule = tactix_rules()[tactix_rule_id("Condition")];
  ConditionPrepared prepared;
  const uint64_t validation_started = now_nanos();
  const bool applicable = condition_prepare(s->kernel, instance, prepared);
  if (rule.id < Stats::MAX_TIMED_RULES)
    s->kernel.stats.rule_nanos[rule.id] += now_nanos() - validation_started;
  if (!applicable)
    return -1;
  std::string candidate = "clause=";
  for (int i = 0; i < clause_count; ++i) {
    if (i)
      candidate.push_back(',');
    candidate += std::to_string(clause[i]);
  }
  candidate += ";witness=";
  for (int i = 0; i < witness_count; ++i) {
    if (i)
      candidate.push_back(',');
    candidate += std::to_string(witness[i]);
  }
  const ApplyResult result = apply_published(s, [&] {
    return apply_rule_structured(
        rule, s->kernel, candidate.c_str(),
        [&] { return condition_commit(s->kernel, instance, prepared); });
  });
  kernel_check_invariants(s->kernel);
  return result_code(s, result);
}

int tactix_define_extension(tactix_solver *s, int gate, int left, int right) {
  if (!s || gate < TACTIX_EXTENSION_AND || gate > TACTIX_EXTENSION_XOR)
    return -1;
  input_complete(s);
  const ExtensionDefinition definition{static_cast<ExtensionGate>(gate), left, right};
  const RuleVTable &rule = tactix_rules()[tactix_rule_id("ExtendedResolution")];
  if (!rule_guard(rule, s->kernel) ||
      !extended_resolution_valid(s->kernel, definition)) return -1;
  const std::string description = "gate=" + std::to_string(gate) +
      ";left=" + std::to_string(left) + ";right=" + std::to_string(right);
  int32_t output = 0;
  if (s->regions) s->regions->begin_definition();
  apply_published(s, [&] {
    return apply_rule_structured_preserve_startup(rule, s->kernel,
        description.c_str(), [&] {
          output = extended_resolution_define(s->kernel, definition);
          return output ? ApplyResult::Ok : ApplyResult::NoOp;
        });
  });
  if (s->regions) s->regions->end_definition(output);
  if (output) s->kernel.variable_retention.insert(static_cast<uint32_t>(output-1));
  kernel_check_invariants(s->kernel);
  return output ? output : -1;
}

static int factor_learned_pair(tactix_solver *s, int first_head, int second_head,
                               const int *tail, int tail_count, int extension) {
  if (!s || !tail || tail_count < 2)
    return -1;
  input_complete(s);
  Kernel &k = s->kernel;
  const auto internal = [&](int external) {
    return external && external != INT32_MIN ? kernel_internalize(k, external) : INVALID_LIT;
  };
  const Lit reuse = internal(extension);
  if (extension && reuse == INVALID_LIT)
    return -1;
  std::vector<Lit> literals;
  literals.reserve(tail_count);
  for (int i = 0; i < tail_count; ++i) {
    const Lit literal = internal(tail[i]);
    if (literal == INVALID_LIT)
      return -1;
    literals.push_back(literal);
  }
  const auto pair = conflict_er_find_learned_pair(
      k, internal(first_head), internal(second_head), std::move(literals));
  if (pair.first.ref == INVALID_REF)
    return -1;
  const RuleVTable &rule = tactix_rules()[tactix_rule_id("ExtendedResolution")];
  std::string description = "learned-pair=" + std::to_string(pair.first.id) +
                            "," + std::to_string(pair.second.id);
  if (extension)
    description += ";extension=" + std::to_string(extension);
  Lit output = INVALID_LIT;
  apply_published(s, [&] {
    return apply_rule_structured_preserve_startup(rule, k, description.c_str(), [&] {
      output = conflict_er_factor_learned_pair(k, pair, reuse);
      return output == INVALID_LIT ? ApplyResult::NoOp : ApplyResult::Ok;
    });
  });
  const int external = output == INVALID_LIT ? 0 : kernel_externalize(k, output);
  if (external && !extension)
    k.variable_retention.insert(static_cast<uint32_t>(external - 1));
  kernel_check_invariants(k);
  return external ? external : -1;
}

int tactix_factor_learned_pair(tactix_solver *s, int first_head, int second_head,
                               const int *tail, int tail_count) {
  return factor_learned_pair(s, first_head, second_head, tail, tail_count, 0);
}

int tactix_factor_learned_pair_with_extension(tactix_solver *s, int first_head,
                                              int second_head, const int *tail,
                                              int tail_count, int extension) {
  if (extension <= 0)
    return -1;
  return factor_learned_pair(s, first_head, second_head, tail, tail_count, extension) > 0
      ? 0 : -1;
}

int tactix_define_conflict_extension(tactix_solver *s, int first_head, int second_head) {
  if (!s || !first_head || !second_head ||
      first_head == INT32_MIN || second_head == INT32_MIN ||
      first_head == second_head || first_head == -second_head)
    return -1;
  input_complete(s);
  Kernel &k = s->kernel;
  const ExtensionDefinition definition{ExtensionGate::Or, -first_head, -second_head};
  const RuleVTable &rule = tactix_rules()[tactix_rule_id("ExtendedResolution")];
  if (!rule_guard(rule, k) || !extended_resolution_valid(k, definition))
    return -1;
  const std::string description = "conflict-extension=" + std::to_string(first_head) +
                                  "," + std::to_string(second_head);
  Lit output = INVALID_LIT;
  apply_published(s, [&] {
    return apply_rule_structured_preserve_startup(rule, k, description.c_str(), [&] {
      output = conflict_er_define_extension(k, kernel_internalize(k, first_head),
                                              kernel_internalize(k, second_head));
      return output == INVALID_LIT ? ApplyResult::NoOp : ApplyResult::Ok;
    });
  });
  const int external = output == INVALID_LIT ? 0 : kernel_externalize(k, output);
  kernel_check_invariants(k);
  return external ? external : -1;
}

int tactix_conflict_er_nominations(const tactix_solver *s,
                                  tactix_conflict_er_nomination *out, int cap) {
  if (!s || !c_array(out, cap))
    return -1;
  if (!s->kernel.conflict_er)
    return 0;
  const auto &nominations = s->kernel.conflict_er->learned_pair_heads;
  const int count = static_cast<int>(std::min(nominations.size(), size_t{INT32_MAX}));
  for (int i = 0; i < std::min(count, cap); ++i) {
    const auto [first, second] = nominations[i];
    out[i] = {first, second};
  }
  return count;
}

int tactix_factor_fx(tactix_solver *s, int gate, int selector, uint64_t work_allowance) {
  static_assert(TACTIX_FX_XOR == static_cast<int>(FxGate::Xor));
  static_assert(TACTIX_FX_ITE == static_cast<int>(FxGate::Ite));
  if (!s || (gate != TACTIX_FX_XOR && gate != TACTIX_FX_ITE) ||
      !selector || selector == INT32_MIN || !work_allowance)
    return -1;
  input_complete(s);
  Kernel &k = s->kernel;
  const Lit seed = kernel_internalize(k, selector);
  const RuleVTable &rule = tactix_rules()[tactix_rule_id("Factor")];
  if (seed == INVALID_LIT || k.value(seed) || kernel_var_retired(k, var_of(seed)) ||
      !rule_guard(rule, k) || !extended_resolution_guard(k))
    return -1;
  const std::string description = "fx-gate=" + std::to_string(gate) +
                                  ";selector=" + std::to_string(selector);
  int output = 0;
  apply_published(s, [&] {
    return apply_rule_structured_preserve_startup(rule, k, description.c_str(), [&] {
      FxOptions options;
      options.gates = static_cast<uint8_t>(gate);
      std::vector<Ref> sources;
      for (const auto [ref, clause] : arena_records(k.arena)) {
        if (!work_allowance || k.stats.factor_ticks == UINT64_MAX || kernel_terminating(k))
          return ApplyResult::NoOp;
        --work_allowance;
        ++k.stats.factor_ticks;
        if (!clause->garbage() && !clause->detached_reason() &&
            clause->size >= 3 && clause->size <= options.maximum_clause_size)
          sources.push_back(ref);
      }
      const auto plan = factor_find_fx(k, seed, sources, options, work_allowance);
      if (!plan)
        return ApplyResult::NoOp;
      const Var fresh_first = k.nvars;
      output = factor_publish_fx(k, *plan, work_allowance);
      if (!output)
        return ApplyResult::NoOp;
      ++k.stats.factorings;
      ++k.stats.factor_fx_publications;
      k.factor_completed = false;
      k.fresh_var_events.push_back({fresh_first, k.nvars});
      return ApplyResult::Ok;
    });
  });
  kernel_check_invariants(k);
  return output ? output : -1;
}

int tactix_regions_begin(tactix_solver *s) {
  if (!s || s->regions) return -1;
  input_complete(s);
  if (s->kernel.level || s->kernel.inconsistent || s->kernel.probing.recording)
    return -1;
  s->regions = std::make_unique<strategy::RegionProgram>(s->kernel);
  external_state_change(s); return 0;
}
int tactix_regions_clear(tactix_solver *s) {
  if (!s) return -1;
  s->regions.reset(); external_state_change(s); return 0;
}
int tactix_region_add(tactix_solver *s, const int *variables, int count) {
  if (!s || !s->regions || !c_array(variables, count)) return -1;
  const int id = s->regions->add_region({variables, size_t(count)});
  if (id >= 0) external_state_change(s);
  return id;
}
static bool region_request(tactix_solver *s, int rule, int literal, int region,
                           uint64_t ticks, strategy::RegionQuery &q) {
  if (!s || !s->regions || region < 0) return false;
  q = {rule, literal, uint32_t(region), ticks};
  return s->regions->valid_query(q);
}
int tactix_region_queue(tactix_solver *s, int rule, int literal, int region,
                        uint64_t ticks) {
  strategy::RegionQuery q;
  if (!region_request(s, rule, literal, region, ticks, q) ||
      !s->regions->enqueue(q)) return -1;
  external_state_change(s); return 0;
}
int tactix_region_apply(tactix_solver *s, int rule, int literal, int region,
                        uint64_t ticks) {
  strategy::RegionQuery q;
  if (!region_request(s, rule, literal, region, ticks, q) ||
      !root_action_guard(s->kernel, false).clausal_certificate().finish()) return -1;
  const auto result = apply_published(s, [&] { return s->regions->apply(q); });
  kernel_check_invariants(s->kernel);
  return result_code(s, result);
}

int tactix_fresh_variable_start(tactix_solver *s) {
  if (!s) return -1;
  input_complete(s);
  const auto extent=s->kernel.external_to_internal.size();
  return extent<INT32_MAX ? int(extent+1) : -1;
}

int tactix_set_variable_retention(tactix_solver *s, int external, int retain) {
  if (!s || external<=0 || (retain!=0 && retain!=1)) return -1;
  input_complete(s);
  auto &k=s->kernel;
  const Lit l=kernel_internalize(k,external);
  if (k.level || l==INVALID_LIT || kernel_var_retired(k,var_of(l))) return -1;
  if (retain) k.variable_retention.insert(uint32_t(external-1));
  else k.variable_retention.erase(uint32_t(external-1));
  external_state_change(s);
  return 0;
}

int tactix_variable_retained(tactix_solver *s, int external) {
  if (!s || external<=0) return -1;
  input_complete(s);
  const Lit l=kernel_internalize(s->kernel,external);
  if (l==INVALID_LIT) return -1;
  return s->kernel.variable_retention.count(uint32_t(external-1)) ? 1:0;
}

int tactix_bump_variable(tactix_solver *s, int external, uint32_t dose) {
  if (!s || external<=0 || !dose) return -1;
  input_complete(s);
  auto &k=s->kernel;
  if (k.inconsistent || k.level || k.conflict_valid || k.pending.valid || !k.h) return -1;
  strategy::SemanticVariableAdvice advice;
  advice.action_id=1;
  advice.source=strategy::state_version(k);
  const Lit literal=kernel_internalize(k,external);
  if (literal==INVALID_LIT) return -1;
  const auto role=kernel_is_solver_extension(k,var_of(literal))
      ? strategy::SemanticVariableRole::IntroducedTheory
      : strategy::SemanticVariableRole::ExistingTheory;
  advice.variables.push_back({uint32_t(external),role,dose});
  strategy::SemanticVariableAdviceResult outcome;
  const auto &rule=tactix_rules()[tactix_rule_id("SemanticVariableAdvice")];
  apply_published(s,[&] {
    return apply_rule_structured_preserve_startup(rule,k,"explicit-variable-priority",[&] {
      outcome=strategy::commit_semantic_variable_advice(k,advice,{1,dose});
      return outcome.status==strategy::SemanticVariableAdviceStatus::Applied
          ? ApplyResult::Ok:ApplyResult::NoOp;
    });
  });
  return outcome.status==strategy::SemanticVariableAdviceStatus::Applied ? 0:-1;
}

int tactix_rule_semantic_instances(tactix_solver *s, int rule_id,
                                   uint64_t *out, int cap) {
  const RuleVTable *r = guarded_rule(s, rule_id, cap < 0);
  if (!r)
    return -1;
  return public_rule_instances(
      s->kernel, r->semantic_instances ? r->semantic_instances : r->instances,
      out, cap);
}

int tactix_apply_semantic_instance(tactix_solver *s, int rule_id,
                                   uint64_t instance) {
  const RuleVTable *r = guarded_rule(s, rule_id);
  if (!r)
    return -1;
  const auto apply = r->apply_semantic_instance ? r->apply_semantic_instance
                                                : r->apply_instance;
  if (!apply && instance != INSTANCE_CANONICAL)
    return -1;
  const ApplyResult result = apply_published(s, [&] {
    if (instance == INSTANCE_CANONICAL || !apply)
      return apply_rule(*r, s->kernel);
    if (r->apply_semantic_instance)
      return apply_rule_semantic_instance(*r, s->kernel, instance);
    return apply_rule_instance(*r, s->kernel, instance);
  });
  check_rule_boundary(s->kernel, r);
  return result_code(s, result);
}

static_assert(TACTIX_ANALYZE_TARGET_CHRONO == ANALYZE_TARGET_CHRONO);
static_assert(TACTIX_ANALYZE_TARGET_CHRONO_ER == ANALYZE_TARGET_CHRONO_ER);
static_assert(TACTIX_ANALYZE_TARGET_CHRONO_ER_AUTO == ANALYZE_TARGET_CHRONO_ER_AUTO);
static_assert(TACTIX_ANALYZE_TARGET_CHRONO_ER_SUBSTITUTE == ANALYZE_TARGET_CHRONO_ER_SUBSTITUTE);
static_assert(TACTIX_ANALYZE_TARGET_CHRONO_ER_NOMINATE == ANALYZE_TARGET_CHRONO_ER_NOMINATE);

int tactix_install_retier_schedule(tactix_solver *s,
                                   const tactix_retier_schedule *schedule) {
  if (!s || !schedule || schedule->growth == 0 ||
      schedule->tier1_relative_permille > 1000 ||
      schedule->tier2_relative_permille > 1000)
    return -1;
  strategy::copy_parameter_fields<RetierScheduleFields>(
      s->kernel.retier_schedule, *schedule);
  return 0;
}

int tactix_read_retier_schedule(tactix_solver *s, tactix_retier_schedule *out) {
  if (!s || !out)
    return -1;
  *out = {};
  strategy::copy_parameter_fields<RetierScheduleFields>(
      *out, s->kernel.retier_schedule);
  return 0;
}

int tactix_online_configure(tactix_solver *s,
                            const tactix_online_program *source,
                            uint64_t revision, int reconfigure_mode) {
  return configure_online_program(s, source, revision, reconfigure_mode);
}


int tactix_online_advance(tactix_solver *s, tactix_online_result *result) {
  if (!s || !result || !s->online)
    return -1;
  strategy::InvocationResult advanced;
  (void)advance_online(s, *s->online, advanced);
  online_result(advanced, *result);
  return 0;
}

tactix_online_executor *tactix_online_executor_create(tactix_solver *s) {
  if (!s) return nullptr;
  if (!s->online_lifetime) s->online_lifetime = std::make_shared<const int>(0);
  return new tactix_online_executor{s, s->online_lifetime, {}};
}

tactix_online_executor *tactix_online_executor_clone(const tactix_online_executor *e) {
  return e && !e->lifetime.expired() ? new tactix_online_executor(*e) : nullptr;
}

void tactix_online_executor_release(tactix_online_executor *e) { delete e; }

int tactix_online_executor_configure(tactix_solver *s, tactix_online_executor *e,
    const tactix_online_program *source, uint64_t revision, int mode) {
  strategy::ReconfigureMode reconfigure;
  if (!e || !e->valid(s) || !online_reconfigure_mode(mode, reconfigure)) return -1;
  strategy::OnlineStrategyProgram program;
  if (!source || !online_program(*source, s->kernel, program) ||
      !e->executor.configure(program, revision, reconfigure)) return -1;
  input_complete(s);
  e->configured = true;
  // A root handoff cannot insert a branch, move the trail or change modes.
  // Classify the immutable sequence once, never at each restart.
  const auto &steps = e->executor.program().sequence;
  e->root_program = std::all_of(steps.begin(), steps.end(), [](const auto &step) {
    const int id = tactix_rule_id(step.rule.c_str());
    return id >= 0 && (tactix_rules()[id].tier == RuleTier::Inprocess ||
        step.rule == "LocalSearchGuidance" || step.rule == "SemanticVariableAdvice" ||
        step.rule == "Propagate" || step.rule == "Lucky" || step.rule == "Walk" ||
        step.rule == "Rephase");
  });
  return 0;
}

int tactix_online_executor_rearm(tactix_solver *s, tactix_online_executor *e,
    uint64_t revision, int mode) {
  strategy::ReconfigureMode reconfigure;
  if (!e || !e->valid(s) || !e->configured || !online_reconfigure_mode(mode, reconfigure))
    return -1;
  const auto program = e->executor.program();
  return e->executor.configure(program, revision, reconfigure) ? 0 : -1;
}

int tactix_online_repeat_round_limit(tactix_solver *s, int mode,
    uint64_t limit, uint64_t *out) {
  if (!s || !out) return -1;
  strategy::OnlineStrategyProgram program;
  if (!online_repeat(mode, limit, program.repeat) ||
      !strategy::validate_online_strategy_program(program)) return -1;
  *out = strategy::repeat_round_limit(s->kernel, program.repeat);
  return 0;
}

int tactix_online_executor_advance(tactix_solver *s, tactix_online_executor *e,
    tactix_online_discovery_budget *pool, tactix_online_execution_result *result) {
  if (!e || !e->valid(s) || !e->configured || !result ||
      (pool && ((pool->unlimited != 0 && pool->unlimited != 1) ||
                (pool->accounting_overflow != 0 && pool->accounting_overflow != 1)))) return -1;
  strategy::Allowance discovery(strategy::WorkUnit::SrDiscoveryTicks,
      !pool || pool->unlimited ? strategy::WorkLimit::unlimited()
                              : strategy::WorkLimit::bounded(pool->limit),
      pool ? pool->consumed : 0, pool && pool->accounting_overflow);
  strategy::InvocationResult out;
  const bool rejected = advance_online(s, e->executor, out, pool ? &discovery : nullptr,
      pool ? strategy::DiscoveryFeedbackPolicy{pool->ticks_per_generator, pool->hard_limit}
           : strategy::DiscoveryFeedbackPolicy{});
  if (pool) {
    pool->limit = discovery.limit().amount();
    pool->unlimited = discovery.limit().is_unlimited();
    pool->consumed = discovery.consumed();
    pool->accounting_overflow = discovery.accounting_overflow();
  }
  online_result(out, result->base);
  result->discovery_progress_units = out.discovery_progress_units;
  result->discovery_entry_required = out.discovery_entry_required;
  result->discovery_exhausted = out.discovery_exhausted;
  result->query_rejected_model = rejected;
  return 0;
}

// The caller can offer specialized steps without introducing another
// strategy loop. The existing executor owns snapshots, effort, publication
// and certification. A plan can resume a pending cursor at a later root.
int tactix_schedule_execute(tactix_solver *s, tactix_schedule *h, const tactix_planner *p) {
  if (!h || !p) return -1;
  const auto index = h->plan.program;
  if (!index || !h->plan.advances) return 0;
  if (!s || !p->menu || index > p->count) return -1;
  auto &k = s->kernel;
  const auto at_root = [&] {
    return !k.level && !k.inconsistent && !k.pending.valid && !k.conflict_valid &&
           !k.dense && kernel_propagation_fixpoint(k) && !k.probing.recording &&
           !(k.affine_matrix_search_session && k.affine_matrix_search_session->has_deferred_reason());
  };
  const auto &selected = p->menu[index - 1];
  auto *e = selected.executor;
  if (e && (!e->valid(s) || !e->root_program)) return -1;
  if (e && e->executor.complete()) {
    h->plan.program = 0;
    return 0;
  }
  if (!at_root()) return 0;
  const auto arm = TACTIX_SCHED_PROGRAM;
  if (tactix_schedule_select(h, TACTIX_OFFER(arm), search_progress(k)) != arm) return 0;
  const auto choice = tactix_schedule_budget(h, arm, e ? h->plan.advances : 1, k.stats.conflicts);
  const auto before = reasoning_sample(k, arm);
  int verdict = 0;
  for (uint64_t i = 0; i < choice.grant && at_root(); ++i) {
    if (kernel_stop_requested(k)) { verdict = -1; break; }
    auto &r = h->last;
    if (!e) {
      r = {};
      r.program = index;
      r.rule = tactix_rule_id("ExtendedResolution");
      r.output = tactix_define_extension(s, selected.gate, selected.left, selected.right);
      r.status = r.output > 0 ? TACTIX_ONLINE_COMPLETED : TACTIX_ONLINE_INAPPLICABLE;
      r.changed = r.output > 0;
      r.applications = r.work = r.changed;
      r.complete = 1;
      h->plan.program = 0; // A fresh definition always needs a fresh request.
      break;
    }
    const auto cursor = e->executor.position();
    tactix_online_execution_result result{};
    if (tactix_online_executor_advance(s, e, nullptr, &result)) { verdict = -1; break; }
    const auto &a = result.base;
    const bool complete = e->executor.complete();
    if (!complete || a.applications || r.program != index)
      r = {a.step_id, a.work, a.applications, index, a.rule_id, a.work_unit,
           a.status, a.made_rule_progress, complete, 0};
    else r.complete = 1; // Closing a sequence alone does not replace the last application.
    if (a.status == TACTIX_ONLINE_SAT) verdict = 10;
    if (a.status == TACTIX_ONLINE_UNSAT) verdict = 20;
    if (a.status == TACTIX_ONLINE_CONFLICT) break; // the ordinary loop owns analysis
    if (a.status == TACTIX_ONLINE_INTERRUPTED || a.status == TACTIX_ONLINE_INVALID_REQUEST ||
        a.status == TACTIX_ONLINE_ACCOUNTING_ERROR || a.status == TACTIX_ONLINE_RESOURCE_EXHAUSTED)
      verdict = -1;
    // A stale or stalled selection needs a fresh policy request. A
    // consumed but unproductive step can still expose another legal step.
    if (verdict || complete || cursor == e->executor.position() ||
        a.status == TACTIX_ONLINE_STALE_REQUEST || a.status == TACTIX_ONLINE_BUDGET_EXHAUSTED) {
      h->plan.program = 0;
      break;
    }
  }
  tactix_schedule_complete(h, choice, before, reasoning_sample(k, arm));
  return verdict;
}

uint64_t tactix_online_executor_consumed(const tactix_online_executor *e, uint64_t id) {
  return e && !e->lifetime.expired() ? e->executor.step_consumed(id) : UINT64_MAX;
}

int tactix_online_executor_complete(const tactix_online_executor *e) {
  return e && !e->lifetime.expired() ? e->executor.complete() : -1;
}

uint64_t tactix_online_step_consumed(tactix_solver *s, uint64_t step_id) {
  return s && s->online ? s->online->step_consumed(step_id) : UINT64_MAX;
}

int tactix_online_complete(tactix_solver *s) {
  return s && s->online ? (s->online->complete() ? 1 : 0) : -1;
}

tactix_bve_order *tactix_bve_order_create(tactix_solver *s,const uint64_t *instances,int count) {
  if(!s||!c_array(instances,count))return nullptr;
  input_complete(s);
  const auto &k=s->kernel;
  if(!s->phase.open()||!s->phase.eliminate()||!s->phase.occurrences_open()||
      k.dense!=&s->phase_occurrences||k.level||k.inconsistent||k.conflict_valid||k.pending.valid||
      !kernel_propagation_fixpoint(k)||k.bve_score_update_hook||k.bve_occurrence_count_image||!k.h)
    return nullptr;
  for(int i=0;i<count;++i) {
    Lit literal;
    if(!lit_of_instance(k,instances[i],&literal))return nullptr;
  }
  if(!s->online_lifetime)s->online_lifetime=std::make_shared<const int>(0);
  return new tactix_bve_order(s,instances,static_cast<uint32_t>(count));
}

void tactix_bve_order_release(tactix_bve_order *o) {
  if(o&&o->active)o->release_pending=true;
  else delete o;
}

int tactix_bve_order_next(tactix_solver *s,tactix_bve_order *o,uint64_t *instance,uint32_t *propagation_begin) {
  if(!o||!instance||!propagation_begin||!o->valid(s))return -1;
  if(o->ordering.empty())return 0;
  *instance=o->ordering.next();*propagation_begin=s->kernel.propagate_head;return 1;
}

int tactix_bve_order_apply(tactix_solver *s,tactix_bve_order *o,int rule_id,uint64_t instance) {
  if(!o||!o->valid(s))return -1;
  const RuleVTable *r=guarded_rule(s,rule_id);
  if(!r||((std::strcmp(r->name,"BVE")||instance==INSTANCE_CANONICAL)&&
      (std::strcmp(r->name,"Propagate")||instance!=INSTANCE_CANONICAL)))return -1;
  tactix_bve_order::Operation operation(*o);
  int result;
  {
    tactix_bve_order::Connection connected(*o);
    result=tactix_apply_instance(s,rule_id,instance);
  }
  o->epoch=s->kernel.strategy_epoch;return result;
}

int tactix_bve_order_propagate(tactix_solver *s,tactix_bve_order *o) {
  if(!o||!o->valid(s))return -1;
  auto &k=s->kernel;
  if(k.level||k.inconsistent||k.conflict_valid||k.pending.valid||k.probing.recording||
      (k.affine_matrix_search_session&&k.affine_matrix_search_session->has_deferred_reason()))
    return -1;
  tactix_bve_order::Operation operation(*o);
  int result;
  {
    tactix_bve_order::Connection connected(*o);
    const auto propagated=apply_published(s,[&] {return propagate_service(k);});
    external_state_change(s);
    kernel_check_invariants(k);
    result=result_code(s,propagated);
  }
  o->epoch=k.strategy_epoch;return result;
}

int tactix_bve_order_flush_units(tactix_solver *s,tactix_bve_order *o,uint32_t trail_from) {
  if(!o||!o->valid(s))return -1;
  auto &k=s->kernel;
  if(k.level||k.inconsistent||k.conflict_valid||k.pending.valid||
      !k.dense->track_order||trail_from>k.propagate_head)return -1;
  tactix_bve_order::Operation operation(*o);
  execution::execute_action(k,execution::CloseStartupCertificateRequest{});
  {
    tactix_bve_order::Connection connected(*o);
    bve_flush_units_while_connected(k,trail_from);
  }
  external_state_change(s);o->epoch=k.strategy_epoch;
  kernel_check_invariants(k);return 0;
}

int tactix_read_bve_candidate(tactix_solver *s,uint64_t instance,tactix_bve_candidate_state *out) {
  if(!s||!out)return -1;
  input_complete(s);
  const auto &k=s->kernel;Lit literal;
  if(!lit_of_instance(k,instance,&literal))return -1;
  const Var v=var_of(literal);
  uint32_t flags=0;
  if(k.value(literal))flags|=TACTIX_BVE_CANDIDATE_ASSIGNED;
  if(kernel_var_retired(k,v))flags|=TACTIX_BVE_CANDIDATE_RETIRED;
  if(v<k.bve_retry.size()&&k.bve_retry[v])flags|=TACTIX_BVE_CANDIDATE_RETRY;
  if(kernel_startup_retained(k,v))flags|=TACTIX_BVE_CANDIDATE_RETAINED;
  if(strategy::bve_affine_support_protected(k,v))flags|=TACTIX_BVE_CANDIDATE_AFFINE;
  if(k.query_projection&&k.query_projection->constrains(k.internal_to_external[v]))
    flags|=TACTIX_BVE_CANDIDATE_QUERY;
  *out={kernel_externalize(k,literal),flags,
      bve_schedule_occurrence_count(k,make_lit(v,false)),
      bve_schedule_occurrence_count(k,make_lit(v,true)),
      k.h?(k.h->stable?k.h->scores.score[v]:double(k.h->links[v].stamp)):0.0};
  return 0;
}

int tactix_query_assumption_floor(tactix_solver *s, uint32_t *out) {
  if (!s || !out || !s->query_owner) return -1;
  const auto floor=s->query_owner->assigned_assumption_floor(s->query_ticket);
  if (!floor) return -1;
  *out=*floor;
  return 0;
}

int tactix_restart_reuse_level(tactix_solver *s, int next_literal,
                               uint32_t floor, uint32_t *out) {
  if (!s || !out || !next_literal || next_literal==std::numeric_limits<int>::min()) return -1;
  if (s->query_owner && !s->query_owner->kernel(s->query_ticket)) return -1;
  const Kernel &k=s->kernel;
  const Lit literal=kernel_internalize(k,next_literal);
  if (!k.h || literal==INVALID_LIT ||
      k.value(literal) || floor>k.level) return -1;
  *out=heuristics_restart_reuse_level_for(s->kernel,var_of(literal),floor);
  return 0;
}

uint64_t tactix_stat(tactix_solver *s, int stat_id) {
  const Kernel &k = s->kernel;
  switch (stat_id) {
  case TACTIX_STAT_CONFLICTS: return k.stats.conflicts;
  case TACTIX_STAT_DECISIONS: return k.stats.decisions;
  case TACTIX_STAT_PROPAGATIONS: return k.stats.propagations;
  case TACTIX_STAT_TICKS: return k.stats.ticks;
  case TACTIX_STAT_LEARNED: return k.stats.learned;
  case TACTIX_STAT_RESTARTS: return k.stats.restarts;
  case TACTIX_STAT_REDUCTIONS: return k.stats.reductions;
  case TACTIX_STAT_SWITCHES: return k.stats.switched;
  case TACTIX_STAT_LEVEL: return k.level;
  case TACTIX_STAT_UNASSIGNED: return k.unassigned;
  case TACTIX_STAT_LAST_LEARNED_GLUE:
    // pending.glue persists after Backjump consumes the pending clause.
    return k.pending.glue;
  case TACTIX_STAT_STABLE:
    // 0 for an unguided solver with no H.
    return k.h && k.h->stable ? 1 : 0;
  case TACTIX_STAT_REPHASED: return k.stats.rephased;
  case TACTIX_STAT_SUBSUMPTIONS: return k.stats.forward_subsumptions;
  case TACTIX_STAT_IRREDUNDANT_CLAUSES: return kernel_irredundant_clauses(k);
  case TACTIX_STAT_ROOT_FIXED: return kernel_logical_root_fixed(k);
  case TACTIX_STAT_BINARY_CLAUSES: return k.binary_ids.size();
  case TACTIX_STAT_STRENGTHENED: return k.stats.strengthened;
  case TACTIX_STAT_VIVIFIED: return k.stats.vivified;
  case TACTIX_STAT_PROBE_FAILED: return k.stats.probe_failed;
  case TACTIX_STAT_BACKBONE_FAILED: return k.stats.backbone_failed;
  case TACTIX_STAT_TRANSITIVE_DELETED: return k.stats.transitive_deleted;
  case TACTIX_STAT_FACTORINGS: return k.stats.factorings;
  case TACTIX_STAT_FACTOR_TICKS: return k.stats.factor_ticks;
  case TACTIX_STAT_BVE_ELIMINATED: return k.stats.bve_eliminated;
  case TACTIX_STAT_BVE_RESOLUTIONS: return k.stats.bve_resolutions;
  // BCE / HyperTernaryRes / Instantiate / Reorder, each a yield/effort pair
  case TACTIX_STAT_BCE_DELETED: return k.stats.bce_deleted;
  case TACTIX_STAT_BCE_TICKS: return k.stats.bce_ticks;
  case TACTIX_STAT_TERNARY_RESOLVENTS: return k.stats.ternary_resolvents;
  case TACTIX_STAT_TERNARY_TICKS: return k.stats.ternary_ticks;
  case TACTIX_STAT_INSTANTIATED: return k.stats.instantiated;
  case TACTIX_STAT_REORDERED: return k.stats.reordered;
  // Each effort id is the counter that family's EFFORT_SPECS meter reads, so
  // the cost-per-unit axis uses the currency the schedule doses in.
  case TACTIX_STAT_VIVIFY_TICKS: return k.stats.vivify_ticks;
  case TACTIX_STAT_PROBE_TICKS: return k.stats.probe_ticks;
  case TACTIX_STAT_BACKBONE_TICKS: return k.stats.backbone_ticks;
  case TACTIX_STAT_TRANSITIVE_TICKS: return k.stats.transitive_ticks;
  case TACTIX_STAT_FORWARD_SUBSUMED: return k.stats.forward_subsumed;
  case TACTIX_STAT_FORWARD_VISITS: return k.stats.forward_visits;
  case TACTIX_STAT_STRENGTHEN_VISITS: return k.stats.strengthen_visits;
  case TACTIX_STAT_INSTANTIATE_TICKS: return k.stats.instantiate_ticks;
  case TACTIX_STAT_SWEEP_EQUIVALENCES: return k.stats.sweep_equivalences;
  case TACTIX_STAT_SWEEP_TICKS:
    // The public Sweep effort statistic follows the currency DefaultPolicy
    // spends.  `sweep_ticks` remains the broader scan diagnostic.
    return k.stats.sweep_ticks_sub;
  case TACTIX_STAT_CONGRUENCE_MERGES: return k.stats.congruence_merges;
  case TACTIX_STAT_CONGRUENCE_TICKS: return k.stats.congruence_ticks;
  case TACTIX_STAT_CCE_DELETED: return k.stats.cce_deleted;
  case TACTIX_STAT_CCE_TICKS: return k.stats.cce_ticks;
  case TACTIX_STAT_SUBSTITUTE_VARS: return k.stats.substitute_vars;
  case TACTIX_STAT_SUBSTITUTE_SCC_LITS: return k.stats.substitute_scc_lits;
  case TACTIX_STAT_HBR_BINARIES: return k.stats.hbr_binaries;
  case TACTIX_STAT_HBR_TICKS: return k.stats.hbr_ticks;
  case TACTIX_STAT_SUBSTITUTE_TICKS: return k.stats.substitute_ticks;
  case TACTIX_STAT_HBR_UNITS: return k.stats.hbr_units;
  case TACTIX_STAT_PARITY_CONSEQUENCE_ATTEMPTS:
    return k.stats.parity_consequence_attempts;
  case TACTIX_STAT_PARITY_CONSEQUENCE_CLAUSES:
    return k.stats.parity_consequence_clauses;
  case TACTIX_STAT_PARITY_CONSEQUENCE_EQUATIONS:
    return k.stats.parity_consequence_equations;
  case TACTIX_STAT_PARITY_CONSEQUENCE_SELECTION_WORK:
    return k.stats.parity_consequence_selection_work;
  case TACTIX_STAT_PARITY_CONSEQUENCE_PREFLIGHT_ADDITIONS:
    return k.stats.parity_consequence_preflight_additions;
  case TACTIX_STAT_PARITY_CONSEQUENCE_ADDITIONS:
    return k.stats.parity_consequence_additions;
  case TACTIX_STAT_PARITY_CONSEQUENCE_DELETIONS:
    return k.stats.parity_consequence_deletions;
  case TACTIX_STAT_PARITY_CONSEQUENCE_HELPERS:
    return k.stats.parity_consequence_helpers;
  case TACTIX_STAT_PARITY_CONSEQUENCE_PUBLISHED:
    return k.stats.parity_consequence_published;
  case TACTIX_STAT_BACKJUMPS: return k.stats.backjumps;
  case TACTIX_STAT_BVE_OTF_STRENGTHENED: return k.stats.bve_otf_strengthened;
  case TACTIX_STAT_BVE_OTF_SUBSUMED: return k.stats.bve_otf_subsumed;
  case TACTIX_STAT_FASTEL_EXTENSIONS_PROTECTED:
    return k.stats.fastel_extensions_protected;
  case TACTIX_STAT_DECISIONS_EXTENSION: return k.stats.decisions_extension;
  case TACTIX_STAT_REGION_QUERIES: return k.stats.region_queries;
  case TACTIX_STAT_REGION_UNITS: return k.stats.region_units;
  case TACTIX_STAT_REGION_LEMMAS: return k.stats.region_lemmas;
  case TACTIX_STAT_REGION_TICKS: return k.stats.region_ticks;
  case TACTIX_STAT_REGION_BUDGET: return k.stats.region_budget;
  case TACTIX_STAT_REGION_INVALIDATED: return k.stats.region_invalidated;
  case TACTIX_STAT_SEARCH_TICKS: return k.stats.search_ticks;
  case TACTIX_STAT_ACTIVE_VARIABLES: return kernel_active_variables(k);
  case TACTIX_STAT_SWEEP_UNITS: return k.stats.sweep_units;
  case TACTIX_STAT_SWEEP_SWEPT: return k.stats.sweep_swept;
  case TACTIX_STAT_LEARNED_GLUE_SUM: return k.stats.learned_glue_sum;
  case TACTIX_STAT_REASON_BUMP_ROUNDS: return k.stats.reason_bump_rounds;
  case TACTIX_STAT_REASON_BUMP_ABORTED: return k.stats.reason_bump_aborted;
  case TACTIX_STAT_BVE_MARKS: return k.stats.bve_marks;
  case TACTIX_STAT_SUBSUME_MATERIAL: return k.subsume_material_count;
  case TACTIX_STAT_SUBSUME_COMPLETE: return k.subsume_complete;
  case TACTIX_STAT_STRENGTHEN_COMPLETE: return k.strengthen_complete;
  case TACTIX_STAT_FACTOR_LITERALS_MARKED: return k.factor_literals_marked;
  case TACTIX_STAT_FACTOR_COMPLETED: return k.factor_completed;
  case TACTIX_STAT_ARENA_WORDS: return k.arena.size();
  case TACTIX_STAT_VARIABLES: return k.nvars;
  case TACTIX_STAT_OUTPUT_VARIABLES: return kernel_num_output_vars(k);
  case TACTIX_STAT_INPUT_CLOSED: return s->input_completed;

  default:
    return UINT64_MAX;
  }
}

uint64_t tactix_config(tactix_solver *s, int cfg_id) {
  const Kernel &k = s->kernel;
  switch (cfg_id) {
  case TACTIX_CFG_BVE_GATES: {
    ScopedStrategySettings settings(&s->default_options);
    return strategy_bve_gates(k.bve_gate_mask);
  }
  case TACTIX_CFG_BVE_BOUND: return k.bve_bound;
  case TACTIX_CFG_FACTOR_BOUND: return k.factor_bound;
  case TACTIX_CFG_FACTOR_COMPOSITE: return k.factor_composite ? 1 : 0;
  case TACTIX_CFG_WORK_BUDGET: return k.work_budget;
  case TACTIX_CFG_VIVIFY_SCOPE: return k.vivify_scope;
  case TACTIX_CFG_SUBSUME_CLAUSE_SIZE:
    return k.subsume_forward_parameters.clause_size_limit;
  case TACTIX_CFG_SUBSUME_LARGE_OCCURRENCES:
    return k.subsume_forward_parameters.large_occurrence_limit;
  case TACTIX_CFG_SUBSUME_BINARY_OCCURRENCES:
    return k.subsume_forward_parameters.binary_occurrence_limit;
  case TACTIX_CFG_STRENGTHEN_CLAUSE_SIZE:
    return k.strengthen_parameters.clause_size_limit;
  case TACTIX_CFG_STRENGTHEN_OCCURRENCES:
    return k.strengthen_parameters.occurrence_limit;
  case TACTIX_CFG_ANALYZE_MINIMIZE_DEPTH:
    return k.analyze_parameters.minimize_depth_limit;
  case TACTIX_CFG_CONGRUENCE_AND_ARITY:
    return k.congruence_parameters.and_arity_limit;
  case TACTIX_CFG_CONGRUENCE_GATE_COUNT:
    return k.congruence_parameters.gate_count_limit;
  case TACTIX_CFG_CONGRUENCE_XOR_ARITY:
    return k.congruence_parameters.xor_arity_limit;
  case TACTIX_CFG_CONGRUENCE_WATCH_ORDER:
    return static_cast<uint64_t>(k.congruence_parameters.binary_watch_order);
  case TACTIX_CFG_INSTANTIATE_MINIMUM_CLAUSE_SIZE:
    return k.instantiate_parameters.minimum_clause_size;
  case TACTIX_CFG_INSTANTIATE_OCCURRENCE_LIMIT:
    return k.instantiate_parameters.occurrence_limit;
  case TACTIX_CFG_INSTANTIATE_MINIMUM_UNASSIGNED:
    return k.instantiate_parameters.minimum_unassigned;
  case TACTIX_CFG_INSTANTIATE_INCLUDE_REDUNDANT:
    return k.instantiate_parameters.include_redundant ? 1 : 0;
  case TACTIX_CFG_BACKBONE_INITIAL_ROUNDS:
    return k.backbone_parameters.initial_rounds;
  case TACTIX_CFG_BACKBONE_MAXIMUM_ROUNDS:
    return k.backbone_parameters.maximum_rounds;
  case TACTIX_CFG_VIVIFY_FLUSH: return k.vivify_flush ? 1 : 0;
  case TACTIX_CFG_VIVIFY_IRREDUNDANT_SORT_RATIO:
    return k.vivify_irredundant_sort_ratio;
  case TACTIX_CFG_INSTANTIATE_NEW_MATERIAL_THRESHOLD:
    return k.instantiate_parameters.new_material_threshold;
  case TACTIX_CFG_GUIDANCE_PUBLICATION:
    return static_cast<uint64_t>(s->guidance_publication);
  case TACTIX_CFG_TOUCH_FILTER: return k.touch_filter ? 1 : 0;
  case TACTIX_CFG_LIKELY_KEPT_REDUNDANT: return k.touch_redundant ? 1 : 0;
  default:
    return UINT64_MAX;
  }
}

int tactix_set_guidance_publication(tactix_solver *s, int mode) {
  if (!s || (mode != TACTIX_GUIDANCE_DISCARD && mode != TACTIX_GUIDANCE_NATIVE))
    return -1;
  s->guidance_publication = mode;
  return 0;
}

int tactix_install_parameters(tactix_solver *s, int rule_id,
                              const tactix_online_parameters *parameters) {
  const auto &rules = tactix_rules();
  if (!s || !parameters || rule_id < 0 ||
      rule_id >= static_cast<int>(rules.size()))
    return -1;
  strategy::InprocessParameters converted;
  if (!online_parameters(*parameters, converted) ||
      !strategy::validate_parameter_installation(
          rules[static_cast<size_t>(rule_id)].name, converted))
    return -1;
  return strategy::install_permanent_parameters(s->kernel, converted) ? 0 : -1;
}

int tactix_install_affine_matrix_profile(
    tactix_solver *s, const tactix_online_affine_matrix_initialize_parameters *p) {
  strategy::AffineMatrixInitializeParameters profile;
  if (!s || !p || !online_affine_matrix(*p, profile))
    return -1;
  const strategy::InprocessParameters converted = profile;
  if (!strategy::validate_parameter_installation("AffineMatrixInitialize", converted))
    return -1;
  return strategy::install_permanent_parameters(s->kernel, converted) ? 0 : -1;
}

int tactix_read_affine_matrix_result(tactix_solver *s, tactix_affine_matrix_result *out) {
  if (!s || !out) return -1;
  *out = {};
  const AffineMatrixSearchSession &session =
      s->structural_action_sessions.affine_matrix_search;
  if (const auto &init = session.last_initialization()) {
    out->initialization_status = static_cast<int>(init->status) + 1;
    out->initialization_result = static_cast<int>(init->result);
    out->unchanged = init->unchanged;
    out->equations = init->equations;
    out->rows = init->rows;
    out->admitted_sources = init->admitted_sources;
  }
  if (const auto &service = session.last_service()) {
    out->service_status = static_cast<int>(service->status) + 1;
    out->service_result = static_cast<int>(service->result);
    out->bcp_pending = service->bcp_pending;
    out->reason_deferred = service->reason_deferred;
    out->reason_materialized = service->reason_materialized;
    out->reason_detached = service->live.detached_reason;
  }
  out->enabled = session.enabled();
  out->persistent = session.persistent();
  out->basis_rank = session.enabled() ? session.basis_rank() : 0;
  return 0;
}

int tactix_install_material_settings(tactix_solver *s, int touch_filter_mode,
                                     int likely_kept_redundant_mode) {
  strategy::SettingOverride touch, kept;
  if (!s || !online_setting_override(touch_filter_mode, touch) ||
      !online_setting_override(likely_kept_redundant_mode, kept))
    return -1;
  const auto selected = [](strategy::SettingOverride value) -> std::optional<bool> {
    if (value == strategy::SettingOverride::Inherit) return std::nullopt;
    return value == strategy::SettingOverride::Enable;
  };
  execution::execute_action(s->kernel, execution::MaterialSettingsRequest{
                                           selected(touch), selected(kept)});
  return 0;
}

namespace {

// Native support records carry these public arguments as their instance.
static_assert(execution::execution_context_argument(execution::ExecutionContext::Startup) ==
              TACTIX_CONTEXT_STARTUP);
static_assert(execution::execution_context_argument(execution::ExecutionContext::Inprocessing) ==
              TACTIX_CONTEXT_INPROCESSING);
static_assert(execution::execution_context_argument(execution::ExecutionContext::Speculation) ==
              TACTIX_CONTEXT_SPECULATION);
static_assert(execution::root_preparation_argument({true, false}, false) ==
                  TACTIX_ROOT_PREPARATION_PROBING &&
              execution::root_preparation_argument({false, false}, true) ==
                  TACTIX_ROOT_PREPARATION_CAPTURE_TARGET &&
              execution::root_preparation_argument({false, true}, false) ==
                  TACTIX_ROOT_PREPARATION_CONSUME_ROOT_PREFIX);
static_assert(execution::PHASE_ELIMINATE == TACTIX_PHASE_ELIMINATE &&
              execution::inprocess_phase_argument(false, 1) ==
                  uint64_t{1} << TACTIX_PHASE_FACTOR_BOUND_SHIFT);
static_assert(execution::COMPACT_FOLD_FIXED == TACTIX_COMPACT_FOLD_FIXED &&
              execution::COMPACT_PUBLISH_RANDOM_ORDER ==
                  TACTIX_COMPACT_PUBLISH_RANDOM_ORDER);
static_assert(static_cast<int>(ResolvedPhase::Heuristic) == TACTIX_WARMUP_PHASE_HEURISTIC &&
              static_cast<int>(ResolvedPhase::Positive) == TACTIX_WARMUP_PHASE_POSITIVE &&
              static_cast<int>(ResolvedPhase::Negative) == TACTIX_WARMUP_PHASE_NEGATIVE &&
              static_cast<int>(ResolvedPhase::Saved) == TACTIX_WARMUP_PHASE_SAVED &&
              static_cast<int>(ResolvedPhase::Target) == TACTIX_WARMUP_PHASE_TARGET);

// A quiescent root: no pending conflict, analysis, occurrence session or
// probing transaction.
bool support_root(const Kernel &k) {
  return !k.inconsistent && !k.level && !k.conflict_valid && !k.pending.valid &&
         !k.dense && !k.probing.recording;
}

// Roots a support derives reach H as a registry dispatch's would under the
// session profile.
void publish_support_roots(tactix_solver *s, size_t begin) {
  if (s->guidance_publication == TACTIX_GUIDANCE_NATIVE)
    HeuristicRulePublisher{}.roots(s->kernel, begin);
}

// Propagates at the root and publishes any roots it derived.
static ApplyResult propagate_publishing_roots(tactix_solver *s) {
  Kernel &k = s->kernel;
  const size_t begin = k.trail.size();
  const uint64_t roots = k.stats.root_assignments;
  const ApplyResult propagated = propagate_apply(k);
  if (k.stats.root_assignments != roots) publish_support_roots(s, begin);
  return propagated;
}

// Leave the open inprocessing phase bracket (DefaultPolicy's phase exit).
int leave_phase(tactix_solver *s) {
  Kernel &k = s->kernel;
  s->factor_dose.reset();
  s->bve_schedule.reset();
  const ApplyResult left = s->phase.exit(
      k, k.inconsistent,
      [&] {
        if (s->guidance_publication == TACTIX_GUIDANCE_NATIVE)
          HeuristicRulePublisher{}.retirements(k);
      },
      [&] { return propagate_publishing_roots(s); });
  if (left == ApplyResult::Unsat) {
    certify_unsat(s);
    return 20;
  }
  return 0;
}

int support_result(tactix_solver *s, ApplyResult result) {
  if (result == ApplyResult::Unsat) {
    certify_unsat(s);
    return 20;
  }
  return result == ApplyResult::NoOp ? 1 : 0;
}

int default_factor_dose(tactix_solver *s, uint64_t operation) {
  Kernel &k = s->kernel;
  const auto &configured = api_detail::strategy_configuration(s).inprocess.factor_parameters;
  auto &dose = s->factor_dose;
  if (operation == TACTIX_FACTOR_DOSE_CONFIGURE) {
    if (dose) return -1;
    auto parameters = configured;
    parameters.fx = parameters.fx && k.stats.factor_fx_publications != 0;
    strategy::install_rule_parameters(k, parameters);
    return 0;
  }
  if (!s->phase.occurrences_open() || k.factor_selection != &s->phase_factor_selection)
    return -1;
  switch (operation) {
  case TACTIX_FACTOR_DOSE_BEGIN:
  case TACTIX_FACTOR_DOSE_BEGIN_DELAYED:
  case TACTIX_FACTOR_DOSE_BEGIN | TACTIX_FACTOR_DOSE_PREVIEW:
  case TACTIX_FACTOR_DOSE_BEGIN_DELAYED | TACTIX_FACTOR_DOSE_PREVIEW:
    if (dose) return -1;
    dose = std::make_unique<DefaultFactorDose>(
        k, s->phase_factor_selection, configured.fx,
        (operation & TACTIX_FACTOR_DOSE_BEGIN_DELAYED) != 0,
        (operation & TACTIX_FACTOR_DOSE_PREVIEW) != 0);
    return dose->consumed_delay();
  case TACTIX_FACTOR_DOSE_RESUME:
  case TACTIX_FACTOR_DOSE_FINISH: {
    if (!dose) return -1;
    if (dose->should_enable_fx()) {
      auto parameters = strategy::FactorParameters::from_kernel(k);
      parameters.fx = true;
      strategy::install_rule_parameters(k, parameters);
      dose->enabled_fx();
    }
    if (operation == TACTIX_FACTOR_DOSE_RESUME) {
      if (!dose->can_resume()) return 0;
      heuristics_consume_rule_advice(k);
      return 1;
    }
    const auto productivity = dose->productivity();
    dose.reset();
    if (productivity == DefaultFactorDose::Productivity::Unproductive)
      return TACTIX_FACTOR_DOSE_UNPRODUCTIVE;
    if (productivity == DefaultFactorDose::Productivity::Productive)
      return TACTIX_FACTOR_DOSE_PRODUCTIVE;
    return 0;
  }
  default:
    return -1;
  }
}

} // namespace

int tactix_propagate(tactix_solver *s) {
  if (!s) return -1;
  input_complete(s);
  Kernel &k = s->kernel;
  if (k.conflict_valid) return -1;
  if (k.inconsistent) return tactix_status(s);
  execution::execute_action(k, execution::CloseStartupCertificateRequest{});
  const ApplyResult result = propagate_publishing_roots(s);
  external_state_change(s);
  check_rule_boundary(k);
  return result_code(s, result);
}

int tactix_support(tactix_solver *s, int support, uint64_t argument) {
  if (!s)
    return -1;
  input_complete(s);
  Kernel &k = s->kernel;
  // Support operations are compound state transitions outside the rule
  // registry.  None may cross an outstanding affine reason debt; the sole
  // legal discharge is the public MaterializeReasons rule operation.
  if (k.affine_matrix_search_session &&
      k.affine_matrix_search_session->has_deferred_reason())
    return -1;
  const auto flags = [&](uint64_t allowed) { return !(argument & ~allowed); };
  int result = -1;
  switch (support) {
  case TACTIX_SUPPORT_DEFAULT_FACTOR_DOSE:
    return default_factor_dose(s, argument);
  case TACTIX_SUPPORT_CLOSE_STARTUP_CERTIFICATE:
    if (argument)
      return -1;
    execution::execute_action(k, execution::CloseStartupCertificateRequest{});
    result = 0;
    break;
  case TACTIX_SUPPORT_PREPARATION_RESTART:
    if (argument > UINT32_MAX || !restart_guard(k))
      return -1;
    {
      const auto restarted = execution::execute_action(
          k, execution::RestartRequest{static_cast<uint32_t>(argument),
                                       execution::RestartPurpose::Preparation});
      k.model_extended = false;
      k.model_values.clear();
      result = support_result(s, restarted);
    }
    break;
  case TACTIX_SUPPORT_ROOT_PREPARATION: {
    if (!flags(TACTIX_ROOT_PREPARATION_PROBING |
               TACTIX_ROOT_PREPARATION_CAPTURE_TARGET |
               TACTIX_ROOT_PREPARATION_CONSUME_ROOT_PREFIX) ||
        k.inconsistent || k.pending.valid || k.dense || k.probing.recording)
      return -1;
    const ApplyResult prepared = execution::execute_action(
        k, execution::RootPreparationRequest{
               (argument & TACTIX_ROOT_PREPARATION_PROBING) != 0,
               (argument & TACTIX_ROOT_PREPARATION_CONSUME_ROOT_PREFIX) != 0},
        [&] {
          if (argument & TACTIX_ROOT_PREPARATION_CAPTURE_TARGET)
            heuristics_update_target_phases(k);
        },
        [&](const execution::RestartRequest &request) {
          return execution::execute_action(k, request);
        },
        [&] { return propagate_publishing_roots(s); });
    result = support_result(s, prepared);
    break;
  }
  case TACTIX_SUPPORT_SPARSE_COLLECT: {
    if (argument || !support_root(k))
      return -1;
    // Derived units stay on the propagation queue for the caller's Propagate,
    // which publishes the roots it assigns.
    const RootCollectOutcome collected =
        execution::execute_action(k, execution::SparseCollectRequest{});
    result = collected == RootCollectOutcome::Refuted ? support_result(s, ApplyResult::Unsat)
             : collected == RootCollectOutcome::Unit  ? 2
             : collected == RootCollectOutcome::NoChange ? 1 : 0;
    break;
  }
  case TACTIX_SUPPORT_COMPACT_RANDOM_ORDER:
    if (argument || !support_root(k) || !k.h)
      return -1;
    execution::execute_action(k, execution::CompactRandomOrderRequest{});
    result = 0;
    break;
  case TACTIX_SUPPORT_COMPACT_VARIABLES: {
    // Any consistent state, as Reduce compacts above the root; the kernel
    // renumbers the trail with the variables.
    if (!flags(TACTIX_COMPACT_FOLD_FIXED | TACTIX_COMPACT_PUBLISH_RANDOM_ORDER) ||
        k.inconsistent || k.conflict_valid || k.pending.valid || k.dense ||
        k.probing.recording)
      return -1;
    const bool compacted = execution::execute_action(
        k, execution::CompactVariablesRequest{(argument & TACTIX_COMPACT_FOLD_FIXED) != 0});
    if (compacted && (argument & TACTIX_COMPACT_PUBLISH_RANDOM_ORDER))
      heuristics_compact_random_order_fixed(k);
    result = compacted ? 0 : 1;
    break;
  }
  case TACTIX_SUPPORT_REDUCTION_PREPARATION:
    if (argument || !restart_guard(k) || k.pending.valid || k.dense ||
        k.probing.recording)
      return -1;
    execution::execute_action(k, execution::ReductionPreparationRequest{},
        [&](size_t begin) { publish_support_roots(s, begin); });
    result = support_result(s, k.inconsistent ? ApplyResult::Unsat : ApplyResult::Ok);
    break;
  case TACTIX_SUPPORT_COLLECT_GARBAGE:
    // kernel_collect_garbage remaps an open occurrence session, so unlike the
    // other root supports it does not require !k.dense.
    if (!flags(TACTIX_COLLECT_SPARSE | TACTIX_COLLECT_PRESERVE_EAGER) ||
        k.inconsistent || k.level || k.conflict_valid || k.pending.valid ||
        k.probing.recording || k.bve_occurrence_count_image)
      return -1;
    execution::execute_action(k, execution::CollectGarbageRequest{
        0, (argument & TACTIX_COLLECT_SPARSE) != 0,
        (argument & TACTIX_COLLECT_PRESERVE_EAGER) != 0});
    result = 0;
    break;
  case TACTIX_SUPPORT_FLUSH_RETIRED_REDUNDANT:
    if (argument || !support_root(k))
      return -1;
    execution::execute_action(k, execution::FlushRetiredRedundantRequest{});
    result = 0;
    break;
  case TACTIX_SUPPORT_BEGIN_BVE_DEFINITION_SESSION:
    if (argument)
      return -1;
    execution::execute_action(k, execution::BeginBveDefinitionSessionRequest{});
    result = 0;
    break;
  case TACTIX_SUPPORT_WARMUP: {
    if (argument > TACTIX_WARMUP_PHASE_TARGET || !support_root(k) || !k.h ||
        !kernel_propagation_fixpoint(k))
      return -1;
    const auto phase = static_cast<ResolvedPhase>(argument);
    const auto warmed = execution::execute_action(k, execution::WarmupRequest{},
        [&] { return execution::warmup_decision(k, phase); }, [](Lit) {},
        [](size_t) {});
    result = warmed.interrupted ? 1 : 0;
    break;
  }
  case TACTIX_SUPPORT_RESEED_GUIDANCE:
    if (argument || !support_root(k) || k.h != &s->heuristics)
      return -1;
    // The session's H is replaced by the one a native policy attaches after
    // preparing the residual seed (DefaultPolicy's residual handoff).
    execution::execute_action(k, execution::HeuristicDetachmentRequest{s->heuristics});
    (void)execution::execute_action(k, execution::ResidualActivationRequest{});
    {
      const std::vector<Var> order = k.input_activation_order;
      s->heuristics = Heuristics{};
      execution::execute_action(k, execution::HeuristicAttachmentRequest{s->heuristics});
      execution::execute_action(k, execution::ResidualImportRequest{order});
    }
    result = 0;
    break;
  case TACTIX_SUPPORT_RESET_GRAPH_LABELING_SESSION:
    if (argument)
      return -1;
    result = execution::execute_action(k, execution::ResetGraphLabelingSessionRequest{}) ? 0 : 1;
    break;
  case TACTIX_SUPPORT_RELEASE_INPUT_ORDER:
    if (argument)
      return -1;
    result = execution::execute_action(k, execution::ReleaseInputBinaryOrderRequest{}) ? 0 : 1;
    break;
  case TACTIX_SUPPORT_CONSUME_ROOT_PREFIX:
    if (argument)
      return -1;
    result = execution::execute_action(k, execution::ConsumeRootPrefixRequest{}) ? 0 : 1;
    break;
  case TACTIX_SUPPORT_ENTER_CONTEXT: {
    if (argument < TACTIX_CONTEXT_STARTUP || argument > TACTIX_CONTEXT_SPECULATION)
      return -1;
    const auto context = argument == TACTIX_CONTEXT_STARTUP
                             ? execution::ExecutionContext::Startup
                         : argument == TACTIX_CONTEXT_INPROCESSING
                             ? execution::ExecutionContext::Inprocessing
                             : execution::ExecutionContext::Speculation;
    s->contexts.emplace_back(context, execution::enter_execution_context(k, context));
    return 0; // a context changes no solver state a client observes
  }
  case TACTIX_SUPPORT_BEGIN_FORWARD_ROUND:
    if (argument)
      return -1;
    result = execution::execute_action(k, execution::BeginForwardRoundRequest{}) ? 0 : 1;
    break;
  case TACTIX_SUPPORT_COMPACT_FASTEL_PREFIX: {
    const Lit lit = kernel_internalize(
        k, static_cast<int32_t>(static_cast<uint32_t>(argument)));
    if (lit == INVALID_LIT || !k.dense || !k.dense->track_order)
      return -1;
    result = execution::execute_action(
                 k, execution::CompactFastelPrefixRequest{lit, static_cast<size_t>(argument >> 32)})
                 ? 0 : 1;
    break;
  }
  case TACTIX_SUPPORT_HOLD_RETIREMENTS:
    // HOLD defers retirement publication; RELEASE ends the hold and publishes
    // the queued events under the session profile; RELEASE_ONLY leaves them
    // for the next publication. Guidance only: no state a rule reads.
    if (argument > TACTIX_RETIREMENTS_RELEASE_ONLY)
      return -1;
    k.retirement_publication_held = argument == TACTIX_RETIREMENTS_HOLD;
    if (argument == TACTIX_RETIREMENTS_RELEASE &&
        s->guidance_publication == TACTIX_GUIDANCE_NATIVE)
      HeuristicRulePublisher{}.retirements(k);
    return 0;
  case TACTIX_SUPPORT_RESCHEDULE_BVE:
    if (argument)
      return -1;
    result = execution::execute_action(k, execution::RescheduleBveCandidatesRequest{}) ? 0 : 1;
    break;
  case TACTIX_SUPPORT_RETIRE_BVE_CANDIDATE: {
    if (!argument || argument > static_cast<uint64_t>(INT32_MAX))
      return -1;
    const Lit lit = kernel_internalize(k, static_cast<int>(argument));
    if (lit == INVALID_LIT)
      return -1;
    result = execution::execute_action(
                 k, execution::RetireBveCandidateRequest{var_of(lit)})
                 ? 0 : 1;
    break;
  }
  case TACTIX_SUPPORT_FORWARD_CLOSURE:
    if (argument > k.trail.size() || k.level || k.conflict_valid ||
        k.pending.valid || k.probing.recording || !k.dense ||
        !k.dense->track_order || k.large_watches_connected)
      return -1;
    execution::execute_action(k,execution::CloseStartupCertificateRequest{});
    result = support_result(s, execution::execute_action(
        k, execution::ForwardClosureRequest{static_cast<uint32_t>(argument)}));
    break;
  case TACTIX_SUPPORT_BVE_FLUSH_UNITS:
    if (!k.dense || !k.dense->track_order || argument > k.propagate_head)
      return -1;
    bve_flush_units_while_connected(k, static_cast<uint32_t>(argument));
    result = 0;
    break;
  case TACTIX_SUPPORT_AFFINE_CENSUS:
    if (argument > 1)
      return -1;
    if (!argument)
      s->affine_census.reset();
    else if (k.affine_capture_epochs_trusted)
      s->affine_census = api_detail::affine_census_stamp(s);
    return 0;
  case TACTIX_SUPPORT_RUN_REGIONS: {
    if (argument)
      return -1;
    if (!s->regions)
      return 1;
    result = support_result(s, s->regions->run());
    break;
  }
  case TACTIX_SUPPORT_STARTUP_RETENTION:
    // DefaultPolicy's initial selection of substitution/elimination choices;
    // explicit applications keep their complete action surface.
    if (argument > 2 || (argument == 1) == s->startup_retention)
      return -1;
    if (argument == 1) {
      s->retention_before = k.substitute_retention;
      k.substitute_retention = k.variable_retention.empty() ? nullptr : &k.variable_retention;
    } else {
      k.substitute_retention = s->retention_before;
      if (argument == 0)
        k.variable_retention.clear();
    }
    s->startup_retention = argument == 1;
    return 0;
  case TACTIX_SUPPORT_MATERIALIZE_COLD_STATE:
    if (argument)
      return -1;
    if (!k.cold_state_deferred)
      return 1;
    execution::execute_action(k, execution::MaterializeColdStateRequest{});
    result = 0;
    break;
  case TACTIX_SUPPORT_ATTACH_HEURISTICS:
    if (argument)
      return -1;
    if (k.h)
      return 1;
    execution::execute_action(k, execution::HeuristicAttachmentRequest{s->heuristics});
    result = 0;
    break;
  case TACTIX_SUPPORT_PUBLISH_ROOTS:
    if (!k.h || argument > k.trail.size())
      return -1;
    heuristics_consume_root_assignments(k, static_cast<size_t>(argument));
    return 0;
  case TACTIX_SUPPORT_CAPTURE_TARGET_PHASES:
    // Guidance only: the stable-only capture a scheduled restart below the
    // current level performs before backtracking (DefaultPolicy's restart).
    if (argument || !k.h)
      return -1;
    heuristics_update_target_phases(k);
    return 0;
  case TACTIX_SUPPORT_CONFLICT_ER_SCOPE:
    if (argument > TACTIX_CONFLICT_ER_RELEASE_COLD ||
        (argument == TACTIX_CONFLICT_ER_RELEASE_COLD && k.level))
      return -1;
    if (k.conflict_er) {
      if (argument == TACTIX_CONFLICT_ER_PHASE_BEGIN)
        k.conflict_er->previous_has_reference = false;
      else if (argument == TACTIX_CONFLICT_ER_PHASE_DISCARD)
        k.conflict_er->learned_pair_heads.clear();
      else if (!k.conflict_er->definitions.empty())
        conflict_er_release_cold_outputs(k);
    }
    return 0;
  case TACTIX_SUPPORT_CONFLICT_ER_BATCH: {
    if (!flags(TACTIX_CONFLICT_ER_CONSUME_NOMINATIONS |
               TACTIX_CONFLICT_ER_BEFORE_ELIMINATION |
               TACTIX_CONFLICT_ER_SMALLER_ROW))
      return -1;
    const uint64_t definitions = k.stats.conflict_er_definitions;
    if (kernel_terminating(k) ||
        !execution::conflict_er_factor_policy_batch(
            k, argument & TACTIX_CONFLICT_ER_CONSUME_NOMINATIONS,
            argument & TACTIX_CONFLICT_ER_BEFORE_ELIMINATION,
            argument & TACTIX_CONFLICT_ER_SMALLER_ROW))
      return 1;
    result = k.stats.conflict_er_definitions == definitions ? 0 : 2;
    break;
  }
  case TACTIX_SUPPORT_LEAVE_CONTEXT:
    if (argument || s->contexts.empty() ||
        (s->phase.open() && s->contexts.size() <= s->phase_contexts))
      return -1;
    execution::leave_execution_context(k, s->contexts.back().first,
                                       s->contexts.back().second);
    s->contexts.pop_back();
    return 0;
  case TACTIX_SUPPORT_ENTER_INPROCESS_PHASE: {
    const bool eliminate = (argument & TACTIX_PHASE_ELIMINATE) != 0;
    if ((argument & ~(TACTIX_PHASE_ELIMINATE | (uint64_t{UINT32_MAX} << 32))) ||
        s->phase.open() || !support_root(k) || k.factor_selection ||
        (eliminate && !k.large_watches_connected))
      return -1;
    s->phase_contexts = s->contexts.size();
    s->phase.enter(k, execution::InprocessPhaseEntryRequest{
                          eliminate, s->phase_factor_selection,
                          static_cast<uint32_t>(argument >> 32)});
    result = 0;
    break;
  }
  case TACTIX_SUPPORT_OPEN_OCCURRENCE_SESSION:
    if (argument || !s->phase.open() || s->phase.occurrences_open() || k.inconsistent ||
        k.level || k.conflict_valid || k.pending.valid || k.dense || k.probing.recording)
      return -1;
    s->phase.open_occurrences(k, s->phase_occurrences);
    result = 0;
    break;
  case TACTIX_SUPPORT_RELEASE_AFFINE_MATRIX:
    // Drop the affine search session's algebraic and proof-planning state;
    // published clauses stay. DETACHED clears without releasing leases.
    if (argument > TACTIX_AFFINE_MATRIX_RELEASE_DETACHED ||
        !k.affine_matrix_search_session ||
        k.affine_matrix_search_session->has_deferred_reason())
      return -1;
    if (argument) k.affine_matrix_search_session->disable();
    else k.affine_matrix_search_session->disable(k);
    result = 0;
    break;
  case TACTIX_SUPPORT_LEAVE_INPROCESS_PHASE:
    if (argument || !s->phase.open() || s->contexts.size() != s->phase_contexts ||
        k.conflict_valid || k.pending.valid || k.probing.recording)
      return -1;
    if (k.dense && (!s->phase.occurrences_open() || k.dense != &s->phase_occurrences))
      return -1;
    if (!s->phase.occurrences_open()) {
      // Without a session only a Probe bracket may close (a structured
      // startup terminal); an Eliminate bracket must reconnect its watches.
      if (s->phase.eliminate() || !k.large_watches_connected ||
          (k.level && !has_sat_assignment(k)))
        return -1;
      if (k.inconsistent || has_sat_assignment(k)) {
        s->phase.exit_terminal(k);
        result = support_result(s, k.inconsistent ? ApplyResult::Unsat : ApplyResult::Ok);
        break;
      }
      s->phase.open_occurrences(k, s->phase_occurrences);
    }
    if (k.level || (k.dense != nullptr && k.dense != &s->phase_occurrences))
      return -1;
    result = leave_phase(s);
    break;
  default:
    return -1;
  }
  if (result == 0 || result == 2 || result == 20)
    external_state_change(s);
  kernel_check_invariants(k); // no-op in NDEBUG
  return result;
}

int tactix_branch_default_random(tactix_solver *s, uint32_t random_word) {
  if (!s)
    return 0;
  const Kernel &k = s->kernel;
  const auto *population = &k.compact_import_order;
  if (k.conflict_er && !k.conflict_er->automatic_outputs_external.empty()) {
    if (!s->public_random_population)
      s->public_random_population = std::make_unique<DefaultBranching>();
    population = &s->public_random_population->random_population(k);
  }
  if (population->empty())
    return 0;
  return kernel_externalize(k, make_lit((*population)[random_word % population->size()], false));
}

int tactix_decide_candidates(tactix_solver *s, int *lits, int cap) {
  if (cap <= 0)
    return 0;
  input_complete(s);
  std::vector<Lit> buf(static_cast<size_t>(cap));
  const uint32_t n =
      heuristics_decide_candidates(s->kernel, buf.data(),
                                   static_cast<uint32_t>(cap));
  for (uint32_t i = 0; i < n; i++)
    lits[i] = kernel_externalize(s->kernel, buf[i]);
  return static_cast<int>(n);
}

int tactix_decide(tactix_solver *s, int elit) {
  input_complete(s);
  if (!decide_guard(s->kernel))
    return -1;
  const Lit l = kernel_internalize(s->kernel, elit);
  if (l == INVALID_LIT)
    return -1;
  // This call bypasses registry dispatch, but consumes the same
  // original-input action boundary as the typed Decide rule.
  s->kernel.close_startup_certificate();
  if (s->kernel.proof && !s->kernel.proof->commit_clause_stream())
    return -1;
  const int ok = decide_apply(s->kernel, l, true) == ApplyResult::Ok ? 0 : -1;
  // NATIVE publication records the decision's target provenance (H), as a
  // DefaultPolicy decision does; whether a target was consumed follows the
  // mode, as there.
  if (!ok && s->guidance_publication == TACTIX_GUIDANCE_NATIVE && s->kernel.h)
    heuristics_note_target_decision(s->kernel, l, s->kernel.h->stable);
  if (!ok)
    external_state_change(s);
  check_rule_boundary(s->kernel);
  return ok;
}

int tactix_status(tactix_solver *s) {
  // Also a verdict-reporting path: a caller that adds a contradictory input and
  // then only asks the status must still get the refutation written.
  input_complete(s);
  if(s->query_owner) {
    if(s->query_owner->poll_terminate(s->query_stop)) {s->query_status=session::QuerySolveStatus::Interrupted;return 0;}
    const auto next=s->query_owner->next_assumption(s->query_ticket);
    if(next.status==session::AssumptionStatus::Restore) {s->query_status=session::QuerySolveStatus::RestorationRequired;return 0;}
    if(next.status==session::AssumptionStatus::BaseUnsat || next.status==session::AssumptionStatus::QueryUnsat) {
      if(next.status==session::AssumptionStatus::QueryUnsat &&
          !s->query_owner->publish_assumption_refutation(s->query_ticket)) {
        s->query_status=session::QuerySolveStatus::ProofFailure;return 0;
      }
      certify_unsat(s);
      return s->query_status==session::QuerySolveStatus::Complete?20:0;
    }
    if(next.status==session::AssumptionStatus::Ready && has_sat_assignment(s->kernel)) {
      const auto model=query_model(s);
      if(model==session::ModelStatus::Valid)return 10;
      if(model!=session::ModelStatus::FalsifiedAssumption)
        s->query_status=model==session::ModelStatus::InvalidQuery?
            session::QuerySolveStatus::RestorationRequired:session::QuerySolveStatus::InvalidModel;
    }
    return 0;
  }
  if (s->kernel.inconsistent) {
    certify_unsat(s);
    return 20;
  }
  // SAT requires every active variable assigned at a propagation fixpoint,
  // with no conflict in flight. Retired, unassigned identities occur in no
  // live clause and kernel_extend_model supplies their external values. A
  // recorded conflict (conflict_valid) or an analyzed but not yet backjumped
  // one (pending.valid) still prevents a verdict.
  if (has_sat_assignment(s->kernel)) {
    prepare_external_model(s);
    return 10;
  }
  return 0;
}

} // extern "C"

namespace tactix::api_detail {
int search_episode(void *opaque, const DefaultStrategyConfig &settings, uint64_t conflicts) {
  auto *s = static_cast<tactix_solver *>(opaque);
  if (s->query_owner || !s->kernel.h || s->kernel.level || s->kernel.conflict_valid)
    return -1;
  if (!s->search_episodes) s->search_episodes = std::make_unique<DefaultPolicy>();
  s->search_episodes->set_search_settings(settings);
  return run_default_policy(s, [&] {
    return s->search_episodes->search_episode(s->kernel, conflicts);
  });
}
} // namespace tactix::api_detail
