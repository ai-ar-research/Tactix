# Embed Tactix in C or C++

Save this program as `solve.c`. It adds `(x1 ∨ x2)` and `¬x1`, solves, and
reads the forced value of `x2`.

```c
#include "tactix.h"
#include <stdio.h>

int main(void) {
    tactix *solver = tactix_init();
    if (!solver)
        return 1;

    tactix_add(solver, 1);
    tactix_add(solver, 2);
    tactix_add(solver, 0);
    tactix_add(solver, -1);
    tactix_add(solver, 0);

    int status = tactix_solve(solver);
    int x2 = status == 10 ? tactix_value(solver, 2) : 0;
    tactix_release(solver);

    if (x2 <= 0)
        return 1;
    puts("x2 is true");
    return 0;
}
```

From the repository root on Linux, install the release build and use its
pkg-config file. This example uses the same GCC toolchain for Tactix and the
client.

```sh
cmake --preset release
cmake --build --preset release --parallel 8 --target tactix tactix_archive
cmake --install build/release --prefix "$PWD/build/install"
export PKG_CONFIG_PATH="$PWD/build/install/lib/pkgconfig:$PWD/build/install/lib64/pkgconfig"
gcc -o solve solve.c $(pkg-config --cflags --libs tactix)
./solve                               # x2 is true
```

In a CMake project, use `find_package(Tactix REQUIRED)` and link your target
with `target_link_libraries(your_target PRIVATE Tactix::tactix)`. Configure
with the same compiler toolchain used to build Tactix and set
`CMAKE_PREFIX_PATH` to the install prefix.

Input uses signed DIMACS literals, with zero ending each clause.
Finish adding clauses before calling status, rule enumeration or solve.
Use `tactix_read_dimacs` to load a complete formula from a stream. To record
a proof, call `tactix_proof` before `tactix_read_dimacs` or the first reasoning
operation. A late or duplicate attachment returns `-1`. Check that return value
before solving.
See [`tactix.h`](../include/tactix.h) for parameter types, return values and
state requirements. To add clauses or change assumptions between solves, use
[IPASIR](incremental.md).

## Find and apply rules

Rule IDs are assigned by the build. To find a rule by name, scan the IDs
from zero to `tactix_rule_count() - 1` with `tactix_rule_name`. After adding
all input, use `tactix_rules_applicable` to list the rules you can run in
the current state.

```c
int capacity = tactix_rule_count();
int ids[capacity];
int count = tactix_rules_applicable(solver, ids, capacity);
for (int i = 0; i < count; ++i)
    printf("%d %s\n", ids[i], tactix_rule_name(ids[i]));
```

Use `tactix_apply` to let the solver choose how to apply a rule. For explicit
control, `tactix_rule_instances` fills a buffer with choices encoded as
`uint64_t` values. The encoding depends on the rule. For `Decide`, each
value encodes a signed DIMACS literal. For example, `TACTIX_LIT_INSTANCE(-2)`
means to branch by setting `x2` false. For `Restart`, the value is the
decision level to keep.

With the ID of `Decide` in `decide_id`, this fragment asks for up to eight
branch choices and applies the first one returned.

```c
uint64_t branch_choices[8];
int num_choices = tactix_rule_instances(solver, decide_id, branch_choices, 8);
if (num_choices > 0)
    return tactix_apply_instance(solver, decide_id, branch_choices[0]);
```

Pass an enumerated instance to the same rule before the next call that
changes solver state. An applicable rule has passed its top-level guard.
A particular action can still have stricter requirements or find no work.

`tactix_apply` and `tactix_apply_instance` return `0` for progress, `1` for an
accepted call with no change, `2` for a detected conflict, `10` for SAT,
`20` for UNSAT, or `-1` for an invalid or inapplicable request. A `2` calls
for conflict handling. These codes describe the two rule-application
functions. Specialized operations document their own result codes. See the
[rule and instance contracts](../include/tactix.h#L411-L446) and the
[instance encodings](../include/tactix.h#L11-L34).

| Purpose | Rules to explore |
| --- | --- |
| Core search | `Decide`, `Propagate`, `ConflictAnalysis` |
| Search control | `Restart`, `Reduce` (learned-clause deletion), `Rephase`, `Reorder`, `SwitchMode` |
| Eliminate or simplify clauses at the root | `BVE`, `BCE`, `CCE`, `SubsumeForward`, `Strengthen`, `Vivify`, `HyperBinaryRes`, `HyperTernaryRes`, `TransitiveReduce`, `Instantiate` |
| Find equivalences, units or reusable gates at the root | `Substitute`, `Congruence`, `Probe`, `Backbone`, `Sweep`, `Factor`, `ExtendedResolution` |
| Root shortcuts and guidance | `Lucky`, `Walk`, `LocalSearchGuidance`, `SemanticVariableAdvice` |
| Parity and finite-field reasoning | `ParityConsequence`, `AffineConsequence`, `AffineMatrixInitialize`, `TseitinCycleBreaking`, `Gf3AffineConsequence`, `Gf3GaussianConsequence`, `Gf3GeneralRowConsequence` |
| Constraint encodings, covers and graphs | `DirectCspSupport`, `DirectPhpRefutation`, `NaryCspEquality`, `NaryCspEqualityAmo`, `NaryCspEqualityTransitivity`, `IndependentSetCover`, `ExactCoverExtension`, `GraphIntervalEquivalence`, `CardinalitySearch` |
| Redundancy and conditional autarkies | `SubstitutionRedundancy`, `Condition` |
| Reversible simplification in IPASIR | `BacktrackableSubsume`, `BacktrackableStrengthen`, `BacktrackableEliminate` |

The [registry](../src/rules/registry.cpp#L224) defines the rule order for this
checkout. See [writing strategies](strategies.md) for scheduling rules and
the [extension guide](extended-resolution.md) for defining new variables.

## Observe solver state

- Read counters with `tactix_stat` and the `TACTIX_STAT_*` constants. For
  named counters, use `tactix_counter_id` and `tactix_counter` or
  `tactix_counter_view`. [Counter contracts](../include/tactix.h#L2300-L2326)
- Use `tactix_observe` with `TACTIX_OBSERVE_*` to check state such as
  pending conflicts. Use the clause, occurrence and branching queries for
  finer control. [Observation contracts](../include/tactix.h#L2333)
- Inspect the built-in schedule through `tactix_strategy_integer`,
  `tactix_strategy_read_step` and `tactix_strategy_read_rule`.
  [Snapshot settings](../include/tactix.h#L2483-L2490) and
  [schedule contracts](../include/tactix.h#L2534-L2561)

## Run built-in search in episodes

Create a handle with `tactix_cdcl_create`. Each `tactix_cdcl_run` starts
at level 0 and runs built-in CDCL up to a verdict, a conflict limit, a
scheduled restart or a point where built-in inprocessing would run. A
return of `0` leaves a propagated root. The episode API returns the same
code for these boundaries and gives no separate stop reason. A due
inprocessing pass is skipped and its schedule advances, so you can resume
even if you do no work there.

Search schedules carry across episodes. Start the next episode at level 0.
The episode can propagate pending units at entry, but it rejects a recorded
unresolved conflict. If your rule returned `2`, handle the conflict before
resuming. The API also rejects incremental sessions and handles from another
solver.

Use `tactix_cdcl_set` for options such as `restart.policy` with value `"2"`
for Luby restarts. Release the handle with `tactix_cdcl_release` when done.
See [how to find and set configuration keys](reference/configuration.md)
and the [episode contract](../include/tactix.h#L388-L406).

## Set per-rule parameters

`tactix_apply` uses the canonical instance. To give one rule its own work
budget, size limit or other typed settings, configure an online program with
`tactix_online_configure` and run it with `tactix_online_advance`. Each
`tactix_online_step` names a rule and can select parameters and instances.
See the [step fields](../include/tactix.h#L1759-L1820) and
[online program calls](../include/tactix.h#L1870-L1876). The [BVE examples](reference/inprocessing.md)
show the canonical choice, a selected variable, and an application with its
own limits.
