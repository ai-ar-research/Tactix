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
`20` for UNSAT, `10` for SAT and `0` when it returns no answer. A started
query consumes its assumptions, even if interrupted. The second query
therefore adds `-1` again. Permanent clauses remain in the session.

Read `ipasir_val` after SAT and `ipasir_failed` after UNSAT. Read them before
the next successful `ipasir_add` or `ipasir_assume`, or before another solve.
Use the exact signed assumption in `ipasir_failed`, such as `-2`. Both
getters return zero without a result of the corresponding kind. An
interrupted query leaves no current result.

## Interpret the failed assumptions

A core is a subset of the assumptions that, together with the permanent
clauses, is unsatisfiable. The default extraction budget is zero. At that
budget Tactix reports the full set of signed assumptions, even if the clauses
already contradict each other. Repeated copies of one literal count once.
Opposite signs count as two assumptions. In this example both assumptions
happen to be necessary, but the default `ipasir_failed` answers do not
establish necessity. A positive `tactix_ipasir_set_core_budget` allows Tactix
to try to extract a smaller subset and produce a proof for it. That
setting limits internal extraction work in ticks. Core minimization has
a separate budget in whole solver queries.

## Tactix extensions

Use [`tactix_ipasir.h`](../include/tactix_ipasir.h) for these optional
operations. The client examples show how each operation fits into a session.

| Task | API and example |
| --- | --- |
| Keep evidence across queries | Acquire an immutable result with `tactix_ipasir_result_acquire`. Its model or core and certificate files survive later solves and session release until you release the handle. [Contract](../include/tactix_ipasir.h#L16-L36) · [Owned result client](../tests/test_ipasir_owned_result.c) |
| Shrink an UNSAT core | Use `tactix_ipasir_minimize_core` for certified deletion probes, with a probe budget and optional fixed assumptions. The result reports whether the core is subset-minimal. [Contract](../include/tactix_ipasir.h#L37-L65) · [Core minimization client](../tests/test_ipasir_minimize.c) |
| Choose a strategy for a query | Select a built-in name with `tactix_ipasir_set_strategy_name` or install a callback with `tactix_ipasir_set_strategy`. For manual control, use `tactix_ipasir_begin`, `tactix_ipasir_next` and `tactix_ipasir_finish` with the borrowed rule API view. [Contract](../include/tactix_ipasir.h#L74) · [Named strategy client](../tests/test_ipasir_cruxmiter.c) · [Programmable client](../tests/test_ipasir_programmable.c) |
| Simplify under assumptions | Set `tactix_ipasir_set_backtrackable_inprocessing(solver, 1)` to try one reversible simplification after propagating the assumptions. Custom strategies can call `BacktrackableSubsume`, `BacktrackableStrengthen` or `BacktrackableEliminate`. Backtracking past the supporting assignments restores affected clauses. [Contract](../include/tactix_ipasir.h#L88-L92) · [Reversible inprocessing client](../tests/test_ipasir_programmable.c) |

### Minimize a core later

Acquire the UNSAT result before advancing the session if you want to keep
it. You can minimize it after other queries on the same live session as
long as the permanent clauses have not changed and there is no pending input
or assumption. Once the session is released, the result remains available
for inspection and checking.

Minimization tries dropping one assumption at a time and uses the session's
selected strategy for each probe. A conclusive UNSAT probe licenses the
deletion. An interrupted probe or an exhausted budget keeps the last
certified subset and may leave minimization incomplete. A subset-minimal
core has no single assumption you can drop while retaining UNSAT and
holding the specified context fixed.

### Check a saved query

The experimental IPASIR frontend writes a bundle as part of every completed
SAT or UNSAT query, with automatic proof-format selection for refutations.
It creates a session directory under `TMPDIR`, or under `/tmp` when that
variable is unset. Include bundle I/O and temporary storage in measurements.
The session retains its published files until release, and an owned result
keeps its own files alive after that. A failure to publish the bundle
can make the query return `0`.

Let `prefix` be the path returned by `tactix_ipasir_result_bundle` on an owned
result. The file `prefix.cnf` contains the permanent clauses at that query
and all its assumptions as unit clauses. Check a SAT result with
`tools/fuzz/checkmodel` and `prefix.model`. For UNSAT, give the CNF and
`prefix.proof` to the [proof checker](cli.md#check-a-proof).

Every published extracted core smaller than the full assumption set has
a `prefix-core.cnf` and `prefix-core.proof` pair. The manifest labels it
`licensed-subset`. Check that pair to verify the smaller core. Its CNF
contains the permanent clauses and only the core assumptions as units.
For a full-set core, check the original query pair. Tactix produces the
certificates, and you run the external checker to verify them.
Core minimization can hold some assumptions fixed. An empty minimized core
then proves the permanent clauses together with those fixed assumptions UNSAT.
The JSON manifest records member hashes and a separate hash of the exact
permanent clause stream. Use the [input-hash contract](../include/tactix_ipasir.h#L33-L36)
if you need to compare that hash with the clauses supplied by your client.

See the [Python API](../python/README.md) for the same session workflow in
Python.
