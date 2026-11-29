# Write a strategy

A Tactix strategy decides which rules to run and when. You can control the
solver at several levels.

- [Customize the opening](#customize-the-opening) by running your own rules
  at the root (decision level 0), then using `tactix_solve` to finish.
- [Interleave inprocessing with CDCL](#interleave-inprocessing-with-cdcl) by
  running built-in conflict-driven clause learning in episodes and doing
  your own simplification between them.
- [Drive search rule by rule](#schedule-search-and-root-work) to choose
  decisions, propagation, conflict analysis, restarts and root work yourself.

## Customize the opening

Use the [C API](c-api.md#find-and-apply-rules) to find and run rules at the
root. Propagate new units as you go, return any verdict the opening finds,
and call `tactix_solve` if the formula is still undecided. Use
`tactix_set_default_option` to configure the built-in strategy before the
handoff.

For multiplier miters, cruxmiter uses `Congruence` and `Substitute` to merge
equivalent signals, then tries `Backbone` to find forced literals. The
handoff looks like this in the [cruxmiter client](../examples/cruxmiter_policy.c).

```c
result = cruxmiter_run(&program, solver, NULL, NULL, stdout);
if (result == CRUXMITER_HANDOFF) result = tactix_solve(solver);
```

For a different opening, the [pigeonhole strategy](../examples/php_er_policy.cpp)
uses [extension variables and local queries](extended-resolution.md) before
handing off.

## Interleave inprocessing with CDCL

Use `tactix_cdcl_run` when you want built-in search with your own
inprocessing schedule. A return of `0` leaves the solver at a propagated
root. Choose which simplification rules to run there, then start the next
episode. Learned clauses and search schedules carry over.

This example tries `Vivify` between episodes of up to 100 conflicts.
`vivify_id` is the rule ID looked up by name. The session starts at level 0.

```c
int solve_with_vivify(tactix *solver, int vivify_id) {
    tactix_cdcl *search = tactix_cdcl_create(solver);
    if (!search)
        return -1;

    int status;
    while ((status = tactix_cdcl_run(solver, search, 100)) == 0) {
        int result = tactix_apply(solver, vivify_id);
        if (result == 10 || result == 20) {
            status = result;
            break;
        }
    }
    tactix_cdcl_release(search);
    return status;
}
```

The [complete episode client](../tests/test_cdcl_search.c) runs both `Probe`
and `Vivify` between episodes and shows how to vary the restart policy.
See the [episode API](c-api.md#run-built-in-search-in-episodes) for stopping
conditions and settings.

## Schedule search and root work

Drive the solver one rule at a time when your strategy needs to choose
branching literals, manage learned clauses or set its own restart schedule.
Use `tactix_rules_applicable` to find legal rules for the current state and
choose what to run next.

- If a conflict is pending, run `ConflictAnalysis` to learn a clause and
  backjump, or to conclude UNSAT at the root.
- If there is no pending conflict, run `Propagate` to a fixpoint before
  using `Decide` again. Propagation can record the next conflict.
- A full `Restart` keeps level 0. A partial `Restart` instance keeps the
  trail through a positive decision level so search can continue there.
  See the [restart payload contract](../include/tactix.h#L11-L18).
- Run root-only simplification and `Walk` at level 0. After a full restart,
  propagate pending units and check rule applicability before doing root
  work. Startup refutations have tighter preconditions and need the
  original input. See [startup refutations](extended-resolution.md#startup-refutations).

## Run the teaching examples

From the repository root, build and run the DPLL demo. It contains its own
SAT and UNSAT formulas.

```sh
cmake --preset release
cmake --build --preset release --target demo1_dpll
build/release/examples/demo1_dpll      # demo1_dpll OK
```

Read the examples in this order to see how the search loop grows.

1. [DPLL](../examples/demo1_dpll.c) branches, propagates, handles conflicts,
   and tries to discard learned clauses after each conflict. The
   [shared search loop](../include/tactix_search_demo.h) implements the
   rule calls. Clauses still used as reasons can survive the purge.
2. [CDCL without restarts](../examples/demo2_no_restarts.c) keeps the learned
   clauses so later branches can use them.
3. [Scripted search](../examples/demo3_scripted_default.c) uses the
   [public search scheduler](../include/tactix_scripted_default.h) to
   coordinate branching, restarts and learned-clause deletion.
4. [Full default strategy](../examples/default_strategy/default_strategy.c)
   adds the root work and search schedule of the built-in strategy using the
   public API. Its [CLI wrapper](../examples/default_strategy/main.c)
   builds as `tactix-default`.

## Build your own strategy

In the source tree, add your C file to `examples/` and register it in
[`examples/CMakeLists.txt`](../examples/CMakeLists.txt).

```cmake
add_executable(my-strategy my_strategy.c)
target_link_libraries(my-strategy PRIVATE tactix_lib)
```

Build it with `cmake --build --preset release --target my-strategy`.
For a separate project, use the [installed C package](c-api.md). Check your
strategy's answers against the original CNF with the
[model](cli.md#check-a-model) and [proof](cli.md#check-a-proof) checkers.

A rule's applicability guard tests whether it can run in the current state.
The rule can still decline a particular request or make no progress. For an
ordinary C session, Tactix reconstructs the original-variable assignment on
SAT. Use the independent model checker to validate that assignment. A proof
attached before reasoning records supported proof-producing steps, and the
checker establishes that the resulting certificate refutes the input. Some
rules have additional guards or certificate requirements. Check the rule's
entry in [`tactix.h`](../include/tactix.h) when you use a specialized action.
