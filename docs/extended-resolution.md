# Extension variables, factoring and startup refutations

Use a fresh variable to name a sub-expression a strategy will use more than
once. The [pigeonhole strategy](../examples/php_er_policy.c) defines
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
definition across several tails can save clauses. With a fresh definition,
the first pair saves one clause and costs three defining clauses, a net
increase of two clauses before other simplification.

The default is `--conflict-er=auto`. Try `--conflict-er=1` for eager definitions or
`--conflict-er=0` to disable them. Library clients can set `TACTIX_CONFLICT_ER` to
`"auto"`, `"1"` or `"0"` with `tactix_set_default_option`.
The [adaptive schedule](cli.md#schedule-optional-reasoning) stops collecting
automatic candidates if the first Eliminate pass ends with no conflict-clause
definition. Later automatic batches need an existing definition to run.
Eager mode keeps collecting candidates.

At a propagated sparse root, `tactix_factor_learned_pair` takes two live
learned clauses of at least three literals each. Supply the two heads and
their shared tail of at least two literals. The source literals must all
be unassigned. The explicit call checks that the rewrite is valid.
Your strategy decides whether its cost is worthwhile.

Use `tactix_define_conflict_extension` if you also want conflict analysis
to use the new definition. To rewrite a pair with an existing definition,
pass its variable to `tactix_factor_learned_pair_with_extension`. That call
looks for all three live defining clauses, including when they came from
an ordinary OR definition. See the
[learned-pair contracts](../include/tactix.h#L480-L501).

## Factor XOR and if-then-else gates

XOR/ITE factoring (FX) finds gates inside original or learned clauses.
For example, `(a ∨ b ∨ R)` and `(¬a ∨ ¬b ∨ R)` become `(z ∨ R)` with
`z ↔ (a ⊕ b)`. Sharing that definition across several pairs can repay
the four defining clauses.

After search starts and Factor has run, the default policy looks for
an initial gate after ordinary factoring. It estimates the cost of
building the index as one unit per arena word and literal slot. If
the index fits in half the pass budget, discovery and publication
can share the other half. Otherwise the policy limits them to unused
work, still capped at half the pass budget.

The first proposal must meet the configured reduction plus the current
elimination growth bound. It must also satisfy one of these conditions.

- Each output sign has enough pairs to cover two defining clauses
  and the required reduction.
- Every pair is too wide for ordinary factoring or has two learned parents.
  Either the number of pairs with two irredundant parents or the number
  of new binary implications must cover the elimination growth bound.
  A large quotient stays in the formula even when its parents would
  have been eligible for clause reduction.
- The gate creates at least one binary clause. The new implications
  (two per binary clause) cover the elimination growth bound, and every
  input has at least as many binary occurrences across its two signs
  as the gate has pairs.

Initially, a search that exhausts its grant can retry at a higher
growth bound. An empty search with work left ends exploration.
If publication is blocked, later searches remain eligible even after
an empty scan. Each retry must pay for rebuilding the index from spare
work. A policy rejection ends exploration in either state. No clause
references carry over between passes.
Only publication enables continued FX. The kernel counts searches in
`factor_fx_probes` and keeps the decision until the kernel is rebuilt.
Explicit FX actions remain available throughout.

Disable automatic FX with `--factor-fx=0` or set
`TACTIX_FACTOR_FX` to `"0"` with `tactix_set_default_option` or
`tactix_ipasir_set_default_option`.

| Setting | Values | Default |
| --- | --- | ---: |
| `TACTIX_FACTOR_FX_GATES` | `xor`, `ite`, `both` | `both` |
| `TACTIX_FACTOR_FX_SCOPE` | `irredundant`, `redundant`, `all` | `all` |
| `TACTIX_FACTOR_FX_MAXIMUM_CLAUSE_SIZE` | Largest clause considered, at least 3 | 20 |
| `TACTIX_FACTOR_FX_MINIMUM_REDUCTION` | Minimum clause savings | 1 |
| `TACTIX_FACTOR_FX_EFFORT_FLOOR` | Effort floor after success, per mille. 0 uses the ordinary Factor budget. | 75 |

Use [`TACTIX_ONLINE_PARAMETERS_FACTOR_FX`](../include/tactix.h#L754)
to set [per-rule parameters](c-api.md#set-per-rule-parameters) for individual
`Factor` steps. For a single attempt, call
[`tactix_factor_fx`](../include/tactix.h#L510-L516) with `TACTIX_FX_XOR` or
`TACTIX_FX_ITE`. Pass the DIMACS number of an existing unassigned variable
to guide which gate to look for, and a positive work allowance. The call
allocates the new variable if factoring succeeds and returns `-1` if it
cannot publish a candidate.

## Ask a local query

Call `tactix_regions_begin` before defining variables to capture their
defining clauses. Register a set of variables with `tactix_region_add`, then
use `tactix_region_apply` to query it now or `tactix_region_queue` to run the
query at the next solve. Both look for a contradiction after assuming the
chosen literal, using root facts already known outside the region.

- Regional `Probe` uses unit propagation on live clauses whose unfixed
  variables lie in the region. Pass `0` as its work argument.
- Regional `Sweep` can use CDCL on the captured defining clauses whose
  unfixed variables lie in the region. To limit that search, pass a
  positive work allowance.

A contradiction can establish the negated literal as a new root unit.
An inconclusive or budget-limited query leaves the unit unproved. For
example, with `(¬x1 ∨ x2) ∧ (¬x1 ∨ ¬x2)` loaded, a regional `Probe`
of `x1` in `{x1, x2}` derives `¬x1`. See the
[region contracts](../include/tactix.h#L518-L546) and the
[Probe and Sweep comparison](../tests/test_region_program.cpp#L16-L30).

## Startup refutations

The default strategy can refute some formulas directly from the input and
emit a pseudo-Boolean proof. Try the [Tseitin fixture](cli.md#generate-a-proof)
for a parity refutation. Custom strategies can use the corresponding
[`Lucky` instances](../include/tactix.h#L607-L616) at startup.

| Method | When it helps | Option and `Lucky` instance |
| --- | --- | --- |
| Matching counts | More independent demands than pools that can each supply one true literal | `TACTIX_STARTUP_MATCHING_COUNT`, `TACTIX_LUCKY_STARTUP_MATCHING_COUNT` |
| Parity | Complete XOR encodings whose sum is inconsistent | `TACTIX_PARITY_REFUTATION_MAXIMUM_ARITY`, `TACTIX_LUCKY_STARTUP_PARITY` |
| Affine quotient | Groups of variables with two distinct residual formulas, yielding a smaller parity system | `TACTIX_STARTUP_AFFINE_QUOTIENT`, `TACTIX_LUCKY_STARTUP_AFFINE_QUOTIENT` |

A matching demand is a clause that needs at least one true literal. In the
[caller-selected matching check](../include/tactix.h#L623-L638), the remaining
demands use distinct variables after removing root-false literals. The
pools partition their literals. Each pair in a pool must conflict by unit
propagation on the original unit and binary clauses.

Parity arity counts variables in one XOR equation. Automatic recognition
accepts maximum arities from 2 to 16, with a default of 8. For discovery above 8, all non-unit input clauses must have the same
width and the run needs a PBP-capable route or no proof output. Fixed DSR
continues without the wide startup refutation. The
[caller-selected parity action](../include/tactix.h#L640-L650) can validate
explicit equation variable sets of up to 24 variables. It is a separate
way to supply the candidates.

Matching counts and affine quotient are enabled by default. Set the
corresponding option to `0` to disable either check.
