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
Use `tactix_read_dimacs` to load a complete formula from a stream. See
[`tactix.h`](../include/tactix.h) for parameter types, return values, and state
requirements. To add clauses or change assumptions between solves, use
[IPASIR](incremental.md).

### Attach a proof

Call `tactix_proof` before `tactix_read_dimacs` or the first reasoning
operation. A late or duplicate attachment returns `-1`. Check the result
before solving.

If fixed DSR needs a [counting follow-on](cli.md#fixed-dsr-and-startup-counting),
the library creates a fresh solver and runs its built-in strategy with the
process environment settings and the session's default-option overrides.
The host process exits with status 1 if the second solve cannot produce
a refutation. See the [C proof-format contract](../include/tactix.h#L51-L63).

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

In Debug builds, each core search step checks the trail and reasons.
At a propagation fixpoint, it also checks for missed units and conflicts.
Full checks of the watch lists run at the root, at terminal states and
after other rule applications. A single online Decide, Propagate or
ConflictAnalysis without parameters or follow-up uses the same checks
as a direct step. Composite programs and calls that apply no rule get
the full audit. Above the root, Debug checks the state before any
other online program or a handoff to the default policy can rebuild it.
To check watch structure after every core step as well, set
`TACTIX_CHECK_EXHAUSTIVE=1` before starting the client. Unset it for
normal Debug runs. Release builds ignore it.

## Apply an inprocessing rule

Bounded variable elimination, or BVE, tries to remove a variable by resolving
clauses with opposite signs of that variable. For example, eliminating
`x1` from `(x1 ∨ x2) ∧ (¬x1 ∨ x3)` leaves `(x2 ∨ x3)`. Tactix
remembers how to recover a value for `x1` when it returns a model.
The bounds help avoid replacing a few clauses with many new ones.

Look up `bve_id` by name as above. Try each form on a fresh session with
the same two clauses loaded at the root. An earlier application can remove
a variable you want to select in a later one.

### Let the rule choose

This calls the canonical BVE round. It tries candidates from its ranking
and stops at the first change, a refutation, or the end of the candidates.

```c
int result = tactix_apply(solver, bve_id);
```

### Choose a variable yourself

Scan the choices returned by `tactix_rule_instances`, or construct a known
BVE payload using the positive DIMACS variable number. This asks BVE to try
`x1` specifically, while keeping the current limits in force.

```c
int result = tactix_apply_instance(solver, bve_id, TACTIX_LIT_INSTANCE(1));
```

A request can make no change when the variable is already fixed, eliminated,
or too costly to eliminate under the current limits. Handle the same
[return codes](#find-and-apply-rules) as in the branching example.

### Give an application its own settings

An online step lets you select the variable and set limits for that one
application. This step tries `x1`, allows up to two non-tautological
resolvents, and keeps the clause count from growing. A zero gate mask
disables gate recognition for this step.
`budget_unlimited` leaves the program's separate work accounting unbounded.
The per-variable bounds still apply.

```c
uint64_t variable = TACTIX_LIT_INSTANCE(1);
tactix_online_step step = {
    .step_id = 1,
    .rule_id = bve_id,
    .granularity = TACTIX_ONLINE_GRANULARITY_ONE,
    .instances = &variable,
    .instance_count = 1,
    .repeat_mode = TACTIX_ONLINE_REPEAT_ONCE,
    .repeat_limit = 1,
    .work_unit = TACTIX_ONLINE_WORK_BVE_TICKS,
    .budget_unlimited = 1,
};
step.parameters.kind = TACTIX_ONLINE_PARAMETERS_BVE;
step.parameters.value.bve = (tactix_online_bve_parameters){
    .occurrence_limit = 20,
    .clause_size_limit = 10,
    .resolvent_size_limit = 10,
    .resolvent_count_limit = 2,
    .xor_arity_limit = 2,
    .definition_cores = 1,
};
tactix_online_program program = {
    .steps = &step,
    .step_count = 1,
    .repeat_mode = TACTIX_ONLINE_REPEAT_ONCE,
    .repeat_limit = 1,
};
tactix_online_result result;
if (tactix_online_configure(solver, &program, 1,
                            TACTIX_ONLINE_RECONFIGURE_RESET) != 0 ||
    tactix_online_advance(solver, &result) != 0)
    return -1;
```

After the call, `result.status` tells you how the step ended and
`result.rule_result` gives the outcome of the rule itself. See the
[API result definitions](../include/tactix.h#L1831-L1866) and
[complete online API tests](../tests/test_online_api.c).

### Set per-rule parameters

For a rule such as BVE, Vivify, Sweep, Factor, or conflict analysis, find its
[profile tag](../include/tactix.h#L740) and matching
`tactix_online_*_parameters` type in the header. The fields and enum
constants give the supported settings. The BVE profile controls gate
families, clause growth, and candidate scope. The Vivify profile selects
its clause scope and allows a bounded dose in an online step.

For later direct calls and steps that inherit settings, use
`tactix_install_parameters` or a dedicated rule setter. Reinstall a needed
profile on a new borrowed IPASIR execution view. For one application, pass
the profile in the step's `parameters` field as in the BVE example.
[Installation contract](../include/tactix.h#L1928-L1948) ·
[Dedicated setters](../include/tactix.h#L256) ·
[Online step fields](../include/tactix.h#L1759-L1820) ·
[Online calls](../include/tactix.h#L1870-L1876)

## Configure the built-in strategy

To adjust a strategy during a solve, include
[`tactix_schedule.h`](../include/tactix_schedule.h) alongside
`tactix.h` and call `tactix_solve_planned`.
[The planner example](strategies.md#drive-the-strategy-with-a-persistent-plan)
shows how to observe completed work and choose the next search settings.
This call takes a borrowed planner and has the same 10, 20 and 0
return codes as `tactix_solve`. Pass a null planner for ordinary solving.

For either call, install a `volatile sig_atomic_t` flag with
[`tactix_set_interrupt`](../include/tactix.h#L2337-L2344). Keep it alive
until you unregister it. The solver reads the flag at safe boundaries.
If a planner raises it during a review, the solver returns 0 (UNKNOWN)
without starting search under the proposed settings. Clear the flag before
retrying or call `tactix_set_interrupt(s, NULL)` to unregister it. On a
borrowed IPASIR execution view, the session can still request termination
independently.

The [standalone C strategy](../examples/default_strategy/tactix_default.h)
takes the flag directly. Pass it as the `stop` argument to
`tactix_default_solve` or `tactix_default_solve_planned`. These functions
replace the handle's interrupt flag for the solve and clear it on exit.
Reinstall the flag before a subsequent built-in solve if you need it.

Use `tactix_set_default_option` to configure the strategy that
`tactix_solve` runs. Use `tactix_ipasir_set_default_option` for a built-in
IPASIR strategy or prefix a CLI command with `NAME=value`. These options
control the schedule, such as when to run Vivify. A typed rule profile
controls how a particular application runs.

| Setting | Example value | Effect |
| --- | --- | --- |
| `TACTIX_FORCE_MODE` | `auto`, `focused` or `stable` | Schedule modes automatically or force one mode |
| `TACTIX_SCHEDULE_POLICY` | `kissat` (default) or `adaptive` | Choose the [reasoning scheduler](strategies.md#schedule-optional-reasoning) |
| `TACTIX_SCHEDULE_TRACE` | `0` or `1` | Trace scheduling decisions to standard error |
| `TACTIX_SLOT_DISABLE` | `Backbone,Sweep` | Disable those scheduled rules |
| `TACTIX_SLOT_ENABLE` | `Vivify` | Enable that rule in the built-in schedule |
| `TACTIX_SLOT_PERMILLE` | `Vivify:200` | Set the rule's effort share in parts per thousand of its work measure |
| `TACTIX_SLOT_MAX_APPLIES` | `Vivify:2` | Cap applications in a scheduled step |
| `TACTIX_FACTOR_FX` | `0` or `1` | Disable or enable XOR/ITE factoring |
| `TACTIX_CONFLICT_ER` | `auto`, `1` (eager), or `0` (disabled) | Choose how conflict-clause definitions are introduced |
| `TACTIX_STARTUP_MATCHING_COUNT` | `0` or `1` | Disable or enable a startup counting check |

Use comma-separated rule names or `Rule:value` pairs for schedule options.
Rule names are case-sensitive. Both setters validate names and values
immediately. An invalid option returns `-1` and preserves the previous
setting. Pass `NULL` as the value to restore the environment or shipped
default. In Python use `session.set_default_option("TACTIX_FACTOR_FX", 0)`
and pass `None` to clear it. Invalid options raise `ValueError`.

See [default strategy options](cli.md#configure-the-default-strategy)
and the [option catalog](../src/policies/default_options.inc).

To confirm an option such as `TACTIX_FORCE_MODE`, inspect the
`c strategy-config` line printed by the run. For plain C, set
`TACTIX_STRATEGY_CONFIG` to `"1"` before calling `tactix_solve`. For the
CLI, set `TACTIX_STRATEGY_CONFIG=1` and keep the normal comment output.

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

Release the handle with `tactix_cdcl_release` when done.

### Configure search episodes

Pass dotted keys and string values to `tactix_cdcl_set`. For example, set
`restart.policy` to `"2"` for Luby restarts and `restart.base_interval` to
`"32"`. Set
`branching.random_seed` to a decimal seed, or `mode.force` to `"0"` for
alternating modes, `"1"` for focused, or `"2"` for stable. Check the return
from `tactix_cdcl_set` for an unknown key or invalid value. For geometric
restarts, `restart.growth_permille` must exceed 1000 so the interval grows.

The handle supplies the search configuration. Supported environment and
session options are applied when the episode enters or refreshes that
configuration. For example, a session's `TACTIX_FORCE_MODE=stable` can
override `mode.force` on the handle. To compare handle settings, clear
overlapping environment and session overrides. See the
[episode API](../include/tactix.h#L388-L406),
[setting names and defaults](../src/policies/default_setting_fields.hpp),
[accepted keys](../src/policies/default_policy.cpp#L1652), and
[validation checks](../src/policies/default_policy.cpp#L1031).

## Observe solver state

- Read counters with `tactix_stat` and the `TACTIX_STAT_*` constants. For
  named counters, use `tactix_counter_id` and `tactix_counter` or
  `tactix_counter_view`. [Counter contracts](../include/tactix.h#L2300-L2326)
- Use `tactix_observe` with `TACTIX_OBSERVE_*` to check state such as
  pending conflicts. Use the clause, occurrence and branching queries for
  finer control. [Observation contracts](../include/tactix.h#L2333)
- Inspect the scheduled steps and rules with `tactix_strategy_read_step`
  and `tactix_strategy_read_rule`. The integer, real, and text getters read
  a reference configuration using snapshot keys such as `mode.force`.
  Use the run's printed configuration for effective default options and
  keep the episode handle's settings separately.
  [Snapshot settings](../include/tactix.h#L2483-L2490) ·
  [Schedule contracts](../include/tactix.h#L2534-L2561)
