# Write a strategy

Start with a few rules at the root (decision level 0), then call
`tactix_solve` to finish with the built-in strategy. The
[cruxmiter program](../src/strategy/presets/cruxmiter.c) propagates units,
alternates `Congruence` and `Substitute` to merge equivalent circuit signals,
then tries `Backbone` to find forced literals. Its
[command-line client](../examples/cruxmiter_policy.c) handles input and uses
this handoff:

```c
result = cruxmiter_run(&program, solver, NULL, NULL, stdout);
if (result == CRUXMITER_HANDOFF) result = tactix_solve(solver);
```

For your own opening, find rules by name with the [C API](c-api.md#find-and-apply-rules).
Use `tactix_apply` at the root, propagate any new units, and pass a terminal
answer back to the caller. Call `tactix_solve` when the opening is done and
the formula is still undecided. Use `tactix_set_default_option` to configure
the built-in strategy before handing over.

## Run the teaching examples

From the repository root, build and run the DPLL demo. It contains its own
SAT and UNSAT formulas.

```sh
cmake --preset release
cmake --build --preset release --target demo1_dpll
build/release/examples/demo1_dpll      # demo1_dpll OK
```

Read the examples in this order as you take over more of the search.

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

## Schedule search and root work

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

To alternate custom root work with built-in CDCL, use
[search episodes](c-api.md#run-built-in-search-in-episodes). For an opening
that defines useful variables, see the
[pigeonhole strategy](../examples/php_er_policy.cpp) and
[extension-variable guide](extended-resolution.md).

## Build your own strategy

In the source tree, add your C file to `examples/` and register it in
[`examples/CMakeLists.txt`](../examples/CMakeLists.txt).

```cmake
add_executable(my-strategy my_strategy.c)
target_link_libraries(my-strategy PRIVATE tactix_lib)
```

Build it with `cmake --build --preset release --target my-strategy`.
For a separate project, use the [installed C package](c-api.md). Check your
strategy's answers with the [model](cli.md#check-a-model) and
[proof](cli.md#check-a-proof) checkers.
