# Incremental solving

Tactix implements the standard [IPASIR](../include/ipasir.h) interface, so a
program written for another incremental solver can use it directly: add
clauses, solve under assumptions, read the model or the failed assumptions, and
repeat. The solver keeps its learned clauses and heuristic state from one query
to the next. [`tactix_ipasir.h`](../include/tactix_ipasir.h) adds what a
standard IPASIR solver does not offer: certified results, core minimization,
your own strategy for each query, and simplification under assumptions.

```c
#include "tactix_ipasir.h"

void *s = ipasir_init();
ipasir_add(s, 1); ipasir_add(s, 2); ipasir_add(s, 0);      /* clause (1 ∨ 2) */
ipasir_assume(s, -1);
int r = ipasir_solve(s);                                   /* 10 SAT, 20 UNSAT */
ipasir_release(s);
```

## Certified results

Every SAT or UNSAT answer is checkable, as in ordinary solving.
`tactix_ipasir_result_acquire` hands you an immutable result. It holds the
status, the model or the failed assumptions, a core of assumption literals, and
the files with the model or the proof. The result stays valid after later
queries, after input changes, and after the session itself is released, so a
program can keep the evidence for each answer. Release every result you
acquire.

The cores are sound but not necessarily small. For a smaller one,
`tactix_ipasir_minimize_core` shrinks an UNSAT core by deletion, solving each probe as
its own certified query, and reports whether the result is subset-minimal.
`tactix_ipasir_set_core_budget` and `tactix_ipasir_set_learn_budget` bound the
work spent on cores and on exporting learned clauses.

## Choosing the strategy for each query

By default each query runs the built-in strategy. There are two ways to change
that:

- `tactix_ipasir_set_strategy_name` selects one of the strategies compiled into
  the library: `"default"`, `"cruxmiter"`, `"chvatal"`, `"dpll"`,
  `"cdcl-no-restarts"` or `"scripted-default"`.
- `tactix_ipasir_set_strategy` installs your own callback. For each query it
  receives a borrowed `tactix *` view of that query and drives it with the same
  rule calls as an ordinary strategy ([c-api.md](c-api.md)), returning 0, 10
  or 20.

To drive one query step by step from outside a callback, call
`tactix_ipasir_begin`. It returns the same view. Then use `tactix_ipasir_next`
to see what the query needs next (assume, propagate, analyze, backtrack or
restore), and `tactix_ipasir_finish` to submit an answer. The solver checks the
answer before accepting it. `tactix_ipasir_set_default_option` configures the
built-in strategy for a session, as `tactix_set_default_option` does for an
ordinary one.

## Simplifying under assumptions

Ordinary inprocessing is unsafe under assumptions, because the next query may
drop them. `tactix_ipasir_set_backtrackable_inprocessing(session, 1)` lets the
solver simplify anyway, in a form it can undo. After propagating a query's
assumptions, it tries one subsumption, strengthening or elimination step at that
level. It puts the affected clauses back when it later backtracks below the
assignments they relied on. A custom strategy can request the same steps itself
as the rules `BacktrackableSubsume`, `BacktrackableStrengthen` and
`BacktrackableEliminate`. Passing 0 turns the automatic attempt off.

## From Python

The [Python API](../python/README.md) wraps sessions, results, core
minimization and custom strategies, and is the quickest way to experiment with
them.
