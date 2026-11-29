# Reuse a solver across queries with IPASIR

Use [`ipasir.h`](../include/ipasir.h) to add permanent clauses and solve
the same formula repeatedly under temporary assumptions. Save this program
as `queries.c`. Both queries use the clause `(x1 ∨ x2)`.

```c
#include "ipasir.h"
#include <stdio.h>

int main(void) {
    void *solver = ipasir_init();
    if (!solver)
        return 1;

    ipasir_add(solver, 1);
    ipasir_add(solver, 2);
    ipasir_add(solver, 0);

    ipasir_assume(solver, -1);
    ipasir_assume(solver, -2);
    if (ipasir_solve(solver) != 20 ||
        !ipasir_failed(solver, -1) || !ipasir_failed(solver, -2)) {
        ipasir_release(solver);
        return 1;
    }
    puts("UNSAT under -1 and -2; both assumptions are in the core");

    ipasir_assume(solver, -1);
    if (ipasir_solve(solver) != 10 || ipasir_val(solver, 2) != 2) {
        ipasir_release(solver);
        return 1;
    }
    puts("SAT under -1; x2 is true");

    ipasir_release(solver);
    return 0;
}
```

Enable the optional shared library and link the client. The following
commands use a separate release build directory and set the runtime library
path on Linux.

```sh
cmake --preset release -B build/ipasir -DTACTIX_BUILD_SHARED_IPASIR=ON
cmake --build build/ipasir --parallel 8 --target tactix_shared
cc -Iinclude -o queries queries.c -Lbuild/ipasir -ltactix_ipasir
LD_LIBRARY_PATH="$PWD/build/ipasir${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ./queries
```

The program prints one UNSAT line and one SAT line. `ipasir_solve` returns
`20` for UNSAT, `10` for SAT and `0` when it returns no answer. Read failed
assumptions after UNSAT and model values after SAT, before changing the input
or solving again. Assumptions are consumed by each solve, so the second query
adds `-1` again. Clauses remain in the session. In the first query, removing
either assumption makes the formula satisfiable, so both are in the core.
A core is a subset of the assumptions that still makes the permanent clauses
UNSAT. It can contain assumptions that a smaller core would omit. The default
extraction budget is zero, which returns the full set of distinct original
assumptions. A positive `tactix_ipasir_set_core_budget` enables an attempt to
extract a smaller certified subset.

## Tactix extensions

Use [`tactix_ipasir.h`](../include/tactix_ipasir.h) for these optional
operations. The client examples show how each operation fits into a session.

| Task | API and example |
| --- | --- |
| Keep evidence across queries | Acquire an immutable result with `tactix_ipasir_result_acquire`. Its model or core and certificate files survive later solves and session release until you release the handle. [Contract](../include/tactix_ipasir.h#L16-L36) · [Owned result client](../tests/test_ipasir_owned_result.c) |
| Shrink an UNSAT core | Use `tactix_ipasir_minimize_core` for certified deletion probes, with a probe budget and optional fixed assumptions. The result reports whether the core is subset-minimal. [Contract](../include/tactix_ipasir.h#L37-L65) · [Core minimization client](../tests/test_ipasir_minimize.c) |
| Choose a strategy for a query | Select a built-in name with `tactix_ipasir_set_strategy_name` or install a callback with `tactix_ipasir_set_strategy`. For manual control, use `tactix_ipasir_begin`, `tactix_ipasir_next` and `tactix_ipasir_finish` with the borrowed rule API view. [Contract](../include/tactix_ipasir.h#L74) · [Named strategy client](../tests/test_ipasir_cruxmiter.c) · [Programmable client](../tests/test_ipasir_programmable.c) |
| Simplify under assumptions | Set `tactix_ipasir_set_backtrackable_inprocessing(solver, 1)` to try one reversible simplification after propagating the assumptions. Custom strategies can call `BacktrackableSubsume`, `BacktrackableStrengthen` or `BacktrackableEliminate`. Backtracking past the supporting assignments restores affected clauses. [Contract](../include/tactix_ipasir.h#L88-L92) · [Reversible inprocessing client](../tests/test_ipasir_programmable.c) |

### Check a saved query

Let `prefix` be the path returned by `tactix_ipasir_result_bundle` on an owned
result. The file `prefix.cnf` contains the permanent clauses at that query
and all its assumptions as unit clauses. Check a SAT result with
`tools/fuzz/checkmodel` and `prefix.model`. For UNSAT, give the CNF and
`prefix.proof` to the [proof checker](cli.md#check-a-proof).

When Tactix publishes a smaller core with its own evidence, check
`prefix-core.cnf` against `prefix-core.proof`. That CNF contains the
permanent clauses and only the certified core assumptions as units.
The full query proof suffices when the core is the full assumption set.
Core minimization can hold some assumptions fixed. An empty minimized core
then proves the permanent clauses together with those fixed assumptions UNSAT.
The JSON manifest records member hashes and a separate hash of the exact
permanent clause stream. Use the [input-hash contract](../include/tactix_ipasir.h#L33-L36)
if you need to compare that hash with the clauses supplied by your client.

See the [Python API](../python/README.md) for the same session workflow in
Python.
