# Writing strategies

In Tactix, a *strategy* is the program that decides which rule the solver
applies next. You write one in C against [`include/tactix.h`](../include/tactix.h),
which [c-api.md](c-api.md) introduces. This page describes the overall shape of
a strategy, walks through two examples, and shows how to compile and run your
own.

## 1. The shape of a strategy

Every strategy alternates between work at the root (decision level 0) and
search:

```text
Root* (Search Restart Root*)*
Search ::= Decide (Propagate | ConflictAnalysis | Decide
                  | Reduce | Rephase | Reorder | SwitchMode | PartialRestart)*
```

Root work covers the inprocessing techniques (elimination, vivification,
subsumption, probing, factoring and so on), `Lucky`, which makes cheap attempts
to find a model or a refutation outright, and `Walk`, which runs local search.
Search is ordinary CDCL, and propagation and conflict analysis take priority
whenever they apply. A partial restart keeps part of the trail and stays within
the search, while a full `Restart` back to level 0 ends it, so that root work
can run again.

The grammar describes what makes sense, not what is enforced:
`tactix_rules_applicable` only tells you which rules are legal in the current
state, and the order is up to you. If you want the built-in search but your own
root work, you don't need to reimplement CDCL; `tactix_cdcl_run` runs the
built-in search one episode at a time
([c-api.md](c-api.md#running-the-built-in-search-between-your-own-steps)).

Besides the standard techniques, Tactix has rules that introduce new variables
and rules that refute certain formulas before search starts: XOR/ITE factoring,
extended resolution on learned clauses, and counting and parity arguments at
startup. [extended-resolution.md](extended-resolution.md) describes them.

For a complete example of this shape, see the
[C default strategy](../examples/default_strategy/default_strategy.c). It
reimplements the built-in strategy, search and inprocessing schedule included,
using nothing but the public interface.

## 2. DPLL in sixty lines

[`examples/demo1_dpll.c`](../examples/demo1_dpll.c) is the classic DPLL search
(branch, propagate, back up on a conflict) written with four rules:

```c
for (;;) {
  if (tactix_status(s)) return tactix_status(s);
  int ids[32];
  const int n = tactix_rules_applicable(s, ids, 32);
  if (has(ids, n, propagate)) {                    /* unit propagation first */
    if (tactix_apply(s, propagate) == 20) return 20;
    continue;
  }
  if (has(ids, n, conflictanalysis)) {             /* a conflict: back up */
    if (tactix_apply(s, conflictanalysis) == 20) return 20;
    tactix_apply_instance(s, reduce, UINT64_MAX - 1); /* forget what was learned */
    continue;
  }
  tactix_apply(s, decide);                         /* otherwise branch */
}
```

The program finds rules by name (`rule_id("Propagate")`), so it keeps working
when rules are added. `ConflictAnalysis` learns a clause from each conflict:
deleting every learned clause right away with `Reduce` gives DPLL, and keeping
them gives CDCL. Every applied rule writes its proof steps, so even this loop
produces checkable proofs.

## 3. A strategy for one family of formulas: cruxmiter

The first case study in the [Tactix paper](https://arxiv.org/abs/2610.24369) asks whether two differently built
multiplier circuits can compute different results. These miter formulas are
hard for standard solvers, but the two circuits share many gates that compute
the same function.
[`examples/cruxmiter_policy.c`](../examples/cruxmiter_policy.c) exploits this
with a short opening before the built-in strategy:

```c
static int solve(struct policy *policy) {
  ...
  result = propagate(policy);                    /* unit propagation */
  ...
  result = gate_closure(policy, &applications);  /* merge equivalent gates */
  ...
  result = dose_rule(policy, policy->backbone, 512, &applications);
  ...
  return tactix_solve(policy->solver);           /* hand over to the built-in strategy */
}
```

`gate_closure` alternates two rules for two to four rounds and stops early when
a round finds nothing new. `Congruence` detects gates with the same inputs,
whose outputs must be equal, and `Substitute` replaces each class of equal
signals by one representative. `Backbone` then fixes the variables that take
the same value in every solution. Before handing over, the program configures
the built-in strategy with `tactix_set_default_option` (eight settings) to stay
in one search mode, with `Vivify` as its only inprocessing technique:

```c
tactix_set_default_option(solver, "TACTIX_FORCE_MODE", "stable");
tactix_set_default_option(solver, "TACTIX_SLOT_PERMILLE", "Vivify:200");
```

On the paper's ten formulas of this family, the strategy was about three times
faster than the built-in strategy and Kissat, with proofs about a third the
size. The second case study,
[`examples/chvatal_policy.c`](../examples/chvatal_policy.c), follows the same
pattern: find a family's structure, exploit it with a short opening of a few
rules, and let the built-in strategy do the rest.

## 4. Extension variables

Strategies can define fresh variables as AND, OR or XOR of existing literals,
keep them through elimination at startup, and raise their branching priority
before calling `tactix_solve`. See
[extended-resolution.md](extended-resolution.md) and the
[pigeonhole strategy](../examples/php_er_policy.cpp).

## 5. Local search

`Walk` runs local search at the root. It never changes the formula; instead,
it hands the best assignment it finds to the search as its saved phases, so if
the assignment satisfies the formula, the next search finishes almost
immediately. You can choose between ProbSAT (`TACTIX_WALK_ALGORITHM_PROBSAT`)
and configuration-checking local search
(`TACTIX_WALK_ALGORITHM_CONFIGURATION_CHECKING`), which scores flips by
weighted make minus break, with aspiration and clause-weight smoothing. Walk
can start from the search's best phases, from all-negative phases or from
random ones, and its parameters bound the number of tries, the flips per try,
and the total work.

## 6. Compiling and running your own strategy

Start from an example: `examples/demo1_dpll.c` is a complete search, and
`examples/cruxmiter_policy.c` is an opening followed by the built-in strategy,
with input and output handled. **Inside the Tactix source tree,** put the file
in `examples/`, add two lines to `examples/CMakeLists.txt` and build it:

```cmake
add_executable(my-strategy my_strategy.c)
target_link_libraries(my-strategy PRIVATE tactix_lib)
```

```sh
cmake --preset release
cmake --build --preset release --target my-strategy
build/release/examples/my-strategy formula.cnf proof
```

**Anywhere else,** against an installed Tactix:

```sh
cmake --install build/release --prefix $HOME/.local      # once, from the Tactix tree
export PKG_CONFIG_PATH=$HOME/.local/lib/pkgconfig           # or lib64, depending on the system
cc -O2 -o my-strategy my_strategy.c $(pkg-config --cflags --libs tactix)
./my-strategy formula.cnf proof
```

A CMake project can use `find_package(Tactix)` and link `Tactix::tactix`. Check
the answers as for the solver itself ([cli.md](cli.md)).

## Where to go next

[`examples/`](../examples/) has more strategies, from CDCL without restarts
(`demo2_no_restarts.c`) to a scripted search scheduler
(`demo3_scripted_default.c`); [`include/tactix.h`](../include/tactix.h) is the
complete public interface.
