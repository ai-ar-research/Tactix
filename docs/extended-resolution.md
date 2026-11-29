# Extension variables, factoring and startup refutations

Use a fresh variable to name a sub-expression a strategy will use more than
once. The [pigeonhole strategy](../examples/php_er_policy.cpp) defines
variables, queries them locally, then hands the formula to `tactix_solve`.

## Define a variable

Start at decision level 0, with no pending conflict or propagation. Check
`TACTIX_STAT_LEVEL` and the `TACTIX_OBSERVE_CONFLICT`,
`TACTIX_OBSERVE_INCONSISTENT` and `TACTIX_OBSERVE_PROPAGATION_FIXPOINT`
observations if your strategy is already running. The clauses must be in
the usual watched-literal representation, called *sparse* in the API. Return
from operations that disconnect those watches before defining a gate.

The operand variables must still be available in the current formula. A
variable fixed at the root can be an operand. A retired variable with no
live representative cannot. With operands `1` and `2` available, define
`z ↔ (x1 ∧ ¬x2)` and raise its branching priority:

```c
int z = tactix_define_extension(solver, TACTIX_EXTENSION_AND, 1, -2);
if (z < 0)
    return -1;
if (tactix_bump_variable(solver, z, 1) != 0)
    return -1;
```

The definition adds `(¬z ∨ x1)`, `(¬z ∨ ¬x2)` and
`(z ∨ ¬x1 ∨ x2)`. You can also define OR and XOR gates or reuse an earlier
output as an operand. Run `Propagate` if units are pending before a
definition or between definitions. The pigeonhole example starts from a
formula with no units pending and constructs its gates directly.
Definitions emit proof steps, and reported models use the original input
variables. See the [extension contract](../include/tactix.h#L460-L478) and
[branching and retention controls](../include/tactix.h#L553-L561).

## Factor learned clauses with extended resolution

If learned clauses `h1 ∨ T` and `h2 ∨ T` share a tail `T`, define
`z ↔ (¬h1 ∨ ¬h2)` and replace the pair with `¬z ∨ T`. Reusing the same
definition across several tails can save clauses.

The CLI uses `--er=auto` by default. Try `--er` for eager definitions or
`--er=off` to disable them. Library clients can set `TACTIX_CONFLICT_ER` to
`"auto"`, `"eager"` or `"off"` with `tactix_set_default_option`.
A custom strategy can factor a pair at a propagated root with
`tactix_factor_learned_pair`, or register an extension and reuse it with
`tactix_factor_learned_pair_with_extension`.
See the [learned-pair contracts](../include/tactix.h#L480-L501).

## Factor XOR and if-then-else gates

XOR/ITE factoring (FX) finds gates inside original or learned clauses.
For example, `(a ∨ b ∨ R)` and `(¬a ∨ ¬b ∨ R)` become `(z ∨ R)` with
`z ↔ (a ⊕ b)`. Sharing that definition across several pairs can repay
the four defining clauses.

FX is enabled in the CLI. Set `TACTIX_FACTOR_FX=0` to disable it, or set
`TACTIX_FACTOR_FX` to `"1"` with `tactix_set_default_option` or
`tactix_ipasir_set_default_option` to enable it in a library client.

| Setting | Values | Default |
| --- | --- | ---: |
| `TACTIX_FACTOR_FX_GATES` | 1 XOR, 2 ITE, 3 both | 3 |
| `TACTIX_FACTOR_FX_SCOPE` | 0 irredundant, 1 redundant, 2 all clauses | 2 |
| `TACTIX_FACTOR_FX_MAXIMUM_CLAUSE_SIZE` | Largest clause considered, at least 3 | 20 |
| `TACTIX_FACTOR_FX_MINIMUM_REDUCTION` | Minimum clause savings | 1 |
| `TACTIX_FACTOR_FX_EFFORT_FLOOR` | Effort floor after success, per mille. 0 uses the ordinary Factor budget. | 75 |

Use [`TACTIX_ONLINE_PARAMETERS_FACTOR_FX`](../include/tactix.h#L754)
to set [per-rule parameters](c-api.md#set-per-rule-parameters) for individual
`Factor` steps, or call
[`tactix_factor_fx`](../include/tactix.h#L510-L516) for one attempt.

## Ask a local query

Call `tactix_regions_begin` before defining variables to capture their
defining clauses. Register a set of variables with `tactix_region_add`, then
use `tactix_region_apply` to query it now or `tactix_region_queue` to run the
query at the next solve. `Probe` uses unit propagation over live clauses.
`Sweep` uses bounded CDCL over captured definitions. Refuting a literal adds
its negation as a root unit. See the
[region contracts](../include/tactix.h#L518-L546).

## Startup refutations

The default strategy can refute some formulas directly from the input and
emit a pseudo-Boolean proof. Try the [Tseitin fixture](cli.md#generate-a-proof)
for a parity refutation. Custom strategies can use the corresponding
[`Lucky` instances](../include/tactix.h#L607-L616) at startup.

| Method | When it helps | Setting |
| --- | --- | --- |
| Matching counts | More disjoint demands than at-most-one pools that can meet them | `TACTIX_STARTUP_MATCHING_COUNT` |
| Parity | Complete XOR encodings whose sum is inconsistent | `TACTIX_PARITY_REFUTATION_MAXIMUM_ARITY` accepts 2–16, with CLI default 8 and library default 4. Above 8, use uniform-width clauses and either PBP or no proof output. |
| Affine quotient | Groups of variables with two distinct residual formulas, yielding a smaller parity system | `TACTIX_STARTUP_AFFINE_QUOTIENT` |

Matching counts and affine quotient are enabled in the CLI and disabled by
default in the library. Set the corresponding option to `0` to disable it
in the CLI, or set it to `"1"` with `tactix_set_default_option` to enable
it in a library client.
