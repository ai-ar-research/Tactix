# The C interface

[`include/tactix.h`](../include/tactix.h) lets a C or C++ program use Tactix as
a library: to solve formulas with the built-in strategy, or to drive the solver
step by step with a strategy of its own. [strategies.md](strategies.md) walks
through example strategies and shows how to compile one.

## Solving with the built-in strategy

```c
#include "tactix.h"
#include <stdio.h>

int main(int argc, char **argv) {
  tactix *solver = tactix_init();
  tactix_proof(solver, "proof", TACTIX_PROOF_PBP);   /* optional */
  FILE *in = fopen(argv[1], "r");
  if (!in || tactix_read_dimacs(solver, in) != 0) return 1;
  fclose(in);
  int result = tactix_solve(solver);                 /* 10 SAT, 20 UNSAT */
  if (result == 10)
    printf("x1 is %s\n", tactix_value(solver, 1) > 0 ? "true" : "false");
  tactix_release(solver);
  return result;
}
```

A **session** (`tactix *`) holds one formula and the solver's state. Clauses can
also be added one literal at a time with `tactix_add`, as in DIMACS: a signed
variable number, and 0 to end the clause.

## Writing your own strategy

Every step the solver can take is a **rule**: propagation, branching
(`Decide`), conflict analysis, restarts, learned-clause deletion (`Reduce`),
and the inprocessing techniques (variable elimination, vivification,
subsumption, probing, and many more). A strategy is a loop that asks which
rules can be applied now, picks one and applies it:

| Call | What it does |
|---|---|
| `tactix_rule_count`, `tactix_rule_name` | list the rules; look a rule's id up by name once |
| `tactix_rules_applicable` | the rules that can be applied in the current state |
| `tactix_apply` | apply a rule in its default way |
| `tactix_rule_instances`, `tactix_apply_instance` | list a rule's choices (for example, which literal to decide) and apply one |
| `tactix_status` | 10 satisfiable, 20 unsatisfiable, 0 undecided |
| `tactix_stat` | counters such as conflicts, decisions or eliminated variables |
| `tactix_solve` | hand over to the built-in strategy from the current state |
| `tactix_set_default_option` | configure the built-in strategy before handing over |

`tactix_apply` returns 0 when the rule changed something, 1 when it changed
nothing, 2 when it found a conflict, 10 or 20 when the formula is decided, and
-1 when the rule does not apply in the current state. The solver does nothing
on its own: only the rules your strategy applies run. Inprocessing rules,
`Lucky` and `Walk` apply only at the root (decision level 0), which a strategy
reaches with a full `Restart`.

You don't have to write a whole solver to get started. A common pattern is a
short opening that exploits the structure of one family of formulas, followed
by `tactix_solve` for the rest.

### The rules

At run time, `tactix_rule_count` and `tactix_rule_name` enumerate the rules,
and `tactix_action_kind` says whether one is a proof rule or a policy operation,
which only changes heuristic state. The public headers describe how to use
each one:

- [`include/tactix.h`](../include/tactix.h) has the rule calls, each rule's
  named instances (`TACTIX_LUCKY_*`, `TACTIX_REPHASE_*`, `TACTIX_REORDER_*`,
  `TACTIX_ANALYZE_TARGET_*`), and each rule's typed settings for online
  programs (`tactix_online_<rule>_parameters`, selected by
  `TACTIX_ONLINE_PARAMETERS_*`).
- [`src/rules/registry.cpp`](../src/rules/registry.cpp) fixes the order of the
rule ids.
- [`include/tactix_ipasir.h`](../include/tactix_ipasir.h) has the incremental
  session, its query views and the switch for backtrackable inprocessing.

| Group | Rules |
|---|---|
| Search, at any level | `Decide`, `Propagate`, `ConflictAnalysis` |
| Search control | `Restart` (full or partial), `Reduce` (learned-clause deletion), `Rephase`, `Reorder`, `SwitchMode` (focused/stable) |
| Inprocessing at the root | `BVE` (bounded variable elimination), `BCE` and `CCE` (blocked and covered clause elimination), `SubsumeForward` (subsumption), `Strengthen` (self-subsuming strengthening), `Vivify`, `Probe` (failed literals), `HyperBinaryRes`, `HyperTernaryRes`, `TransitiveReduce`, `Substitute` (equivalent literals), `Congruence` (gate congruence closure), `Backbone`, `Sweep` (equivalences by local search), `Instantiate`, `Factor` (clause factoring, including FX), `ExtendedResolution` |
| Other root actions | `Lucky` (quick model and refutation attempts, including the startup refutations), `Walk` (local search), `LocalSearchGuidance` (install a local-search assignment as target phases), `SemanticVariableAdvice` (branching advice for structural variables) |
| Structure-specific, at the root | parity and GF(2): `ParityConsequence`, `AffineConsequence`, `AffineMatrixInitialize`, `TseitinCycleBreaking`; GF(3): `Gf3AffineConsequence`, `Gf3GaussianConsequence`, `Gf3GeneralRowConsequence`; CSP encodings: `DirectCspSupport`, `DirectPhpRefutation`, `NaryCspEquality`, `NaryCspEqualityAmo`, `NaryCspEqualityTransitivity`; covers and graphs: `IndependentSetCover`, `ExactCoverExtension`, `GraphIntervalEquivalence`, `CardinalitySearch`; symmetry: `SubstitutionRedundancy`; explicit conditional autarkies: `Condition` |
| Incremental queries only | `BacktrackableSubsume`, `BacktrackableStrengthen`, `BacktrackableEliminate` |

A strategy that makes all of its own scheduling decisions also needs to see the
state those decisions depend on. These calls read it:

| Call | What it reads |
|---|---|
| `tactix_counter_id`, `tactix_counter_view` | a named solver counter, as a pointer that stays current |
| `tactix_observe` | a solver observation (`TACTIX_OBSERVE_*`), such as a variable's state |
| `tactix_occurrences`, `tactix_clause`, `tactix_binary_partners`, `tactix_literal_value` | the clause database |
| `tactix_branch_next`, `tactix_branch_phase`, `tactix_branch_rank` | the branching heuristic |
| `tactix_strategy_integer`, `tactix_strategy_read_step`, `tactix_strategy_read_rule` | the built-in strategy's settings, inprocessing program and per-rule schedule |

As a demonstration, `examples/default_strategy/` reimplements the whole
built-in strategy in C with these calls; it makes the same decisions and writes
the same proofs as `tactix_solve`.

## Running the built-in search between your own steps

Often you want the built-in CDCL search but your own inprocessing. For that,
Tactix runs its search in **episodes**: each one starts at the root and stops
at the next restart, at the point where the built-in strategy would
inprocess, after a given number of conflicts, or when it finds an answer. You
can then do your own root work and start the next episode:

```c
tactix_cdcl *search = tactix_cdcl_create(s);
tactix_cdcl_set(search, "restart.policy", "2");   /* Luby restarts */
int r;
do my_root_work(s); while (!(r = tactix_cdcl_run(s, search, 10000)));
tactix_cdcl_release(search);                       /* r is 10 or 20 */
```

This is exactly how the built-in strategy works: it runs the same episodes
back to back, with its own inprocessing in between. `tactix_cdcl_run` returns 0
when an episode ends without an answer, leaving the solver at the root. It
returns -1 if the session is incremental, is not at the root, or is not the
one the handle was created for.

The restart, mode and reduction schedules belong to the session, so they carry
on from one run to the next. The handle only holds settings, and you can change
them between runs. Settings are named `group.name` after the built-in
strategy's search options, in the groups branching, analysis, restart, mode,
reduction, rephase and reorder. For example, `restart.policy` picks the restart
scheme (0 native, 1 glue, 2 Luby, 3 geometric, 4 fixed, 5 none), and
`mode.force` picks the search mode (0 alternate between focused and stable,
1 focused only, 2 stable only). `tactix_cdcl_set` returns -1 for an unknown key
or an invalid value. Every rule is still available on its own, so you can also
rebuild the search step by step if you need finer control.

## Settings for one application

`tactix_apply` always uses a rule's default settings. To run a rule once with
its own settings, such as a work budget, a size limit or a random seed, submit
a short **online program** with `tactix_online_configure` and run it with
`tactix_online_advance`. Each step of the program (`tactix_online_step`) names
a rule, its typed parameters, optionally the instances to apply it to, and how
often and how far to run it. `include/tactix.h` documents the fields.

## Incremental solving

[`tactix_ipasir.h`](../include/tactix_ipasir.h) extends the standard IPASIR
interface ([`ipasir.h`](../include/ipasir.h)) with programmable sessions. A
session keeps one solver across queries with new clauses and assumptions, and a
custom strategy can drive each query with the same rule calls as above. The
[Python API](../python/README.md) wraps these sessions.

Normally, simplification under assumptions is unsafe, because the next query
may drop them. `tactix_ipasir_set_backtrackable_inprocessing(session, 1)` lets
the solver simplify anyway, in a form it can undo. After propagating a query's
assumptions, it tries one subsumption, strengthening or elimination step at
that level, and puts the affected clauses back when it later backtracks below
the assignments they relied on. Custom strategies can request the same steps as
`BacktrackableSubsume`, `BacktrackableStrengthen` and `BacktrackableEliminate`.
Passing 0 turns the automatic attempt off.

## Proofs and models

The solver refuses (with -1) any rule that would be unsound in the current
state, and every rule it applies writes its own proof steps. So whatever your
strategy does, an unsatisfiable answer comes with a proof that the external
checkers accept, and a satisfiable answer with a satisfying assignment. A poor
strategy can be slow or never finish, but it cannot produce a wrong answer.
