# Extension variables, factoring and startup refutations

Some formulas become much easier once the solver can name a useful
sub-expression with a new variable. Tactix supports this in several ways: you
can define variables yourself, the solver can factor learned clauses through
new variables (extended resolution), and it can factor clauses that hide an XOR
or if-then-else gate (FX). This page also covers a related set of startup
techniques that refute certain formulas with counting and parity arguments
before search begins.

All of these write their own proof steps. A definition never removes a solution
of the original formula, and the variables you add are left out of the models
Tactix reports.

## Defining a variable

At a propagated root, `tactix_define_extension` adds a fresh positive DIMACS
variable that is equivalent to the AND, OR or XOR of two literals:

```c
int z = tactix_define_extension(s, TACTIX_EXTENSION_OR, a, b);
if (z < 0) return -1;                       /* the solver declined */
if (tactix_bump_variable(s, z, 1)) return -1;
int result = tactix_solve(s);
```

The operands can be negated, repeated or complementary, and they can be
variables you defined earlier. If propagation has left root units pending,
propagate them before defining the next gate. The defining clauses go into the
proof as RAT steps, which is what makes adding a fresh variable sound.

## Extended resolution on learned clauses

CDCL often learns several clauses that differ only in a couple of literals.
Suppose it has learned `h1 ∨ T` and `h2 ∨ T`, which share the tail `T`. With a
fresh variable `z ↔ ¬h1 ∨ ¬h2`, both clauses can be replaced by the single
clause `¬z ∨ T`, which follows from them by unit propagation. If the same two
heads appear with many different tails, one definition replaces all of those
pairs. `tactix_factor_learned_pair(s, h1, h2, tail, tail_count)` performs one
such replacement, at a propagated root outside variable elimination.

The `tactix` command line does this automatically by default (`--er=auto`).
Pass `--er=off` to disable it, or `--er` to publish a definition as soon as a
single pair is seen. In automatic mode, the solver watches conflict analysis
for two consecutive learned clauses with the same tail and remembers their
heads. Later, at the root after its regular inprocessing, it looks through all
live learned clauses for pairs with those heads. It can also do this after
`Reduce` at a full restart that was already scheduled, but at most once between
two inprocessing phases.

A definition is only worth adding if it saves more than it costs, so the solver
publishes one only when:

- at least five pairs share the two heads, and each pair pays for its own
  estimated storage;
- the group as a whole reduces the number of live clauses plus variables;
- at least one replacement clause inherits enough glue (LBD) and recent use to
  survive `Reduce`.

Until some definition has actually lowered a learned clause's LBD, it is
stricter still, and also asks for five replacements whose inherited LBD is
smaller than their tail.

Once a definition exists, conflict analysis substitutes it into newly learned
clauses. Each substitution that lowers LBD keeps the definition protected from
`Reduce`; when that protection runs out, the new variable can be eliminated like
any other. If your strategy runs conflict analysis itself, the payloads
`TACTIX_ANALYZE_TARGET_CHRONO_ER` and `TACTIX_ANALYZE_TARGET_CHRONO_ER_AUTO`
give you the eager and automatic behaviour.

You can also take each step yourself:

1. Apply `TACTIX_ANALYZE_TARGET_CHRONO_ER_NOMINATE` during conflict analysis to
   record matching heads, and read them back with
   `tactix_conflict_er_nominations`. You can also pick heads from the learned
   clauses directly.
2. At a propagated root outside elimination, register a definition for those
   heads with `tactix_define_conflict_extension`.
3. Call `tactix_factor_learned_pair_with_extension` for each pair you want to
   replace. It checks that both clauses are still live before rewriting them.
4. Apply `TACTIX_ANALYZE_TARGET_CHRONO_ER_SUBSTITUTE` when you want conflict
   analysis to use the registered definitions without recording new heads.

## Branching on new variables

New ER and FX variables start at the bottom of the VMTF queue with a zero
EVSIDS score, and ordinary bumping during search raises them as they become
useful. In focused mode, random decisions avoid automatic ER variables while
there is another choice. The built-in strategy keeps ER variables through its
startup elimination; `tactix_set_variable_retention` changes that. To prefer a
variable explicitly, use `tactix_bump_variable`, which raises its priority
without touching its phase, or decide it directly with `tactix_decide`.

## Local queries over definitions

A definition by itself rarely tells the solver what a strategy has in mind. The
[pigeonhole strategy](../examples/php_er_policy.cpp) shows the usual pattern: it
defines its variables, queues a few local queries about them, and then calls
`tactix_solve`.

Call `tactix_regions_begin` before making the definitions, so their clauses are
captured, and register each set of variables of interest with
`tactix_region_add`. `tactix_region_apply` runs a query right away, while
`tactix_region_queue` runs it when the next solve starts. A Probe query uses
unit propagation over the live clauses; a Sweep query runs a small bounded CDCL
search over the captured definitions. When a query refutes a literal, its
negation becomes a root unit. A query that is declined or inconclusive simply
has no effect. See [`tactix.h`](../include/tactix.h) for return values and
budgets.

## XOR/ITE factoring (FX)

FX looks for pairs of clauses that encode a gate. For example,
`(a ∨ b ∨ R)` and `(¬a ∨ ¬b ∨ R)` together say `(a ⊕ b) ∨ R`, so with a fresh
`z ↔ a ⊕ b` they become the single clause `(z ∨ R)`. Similarly, `(s ∨ e ∨ R)`
and `(¬s ∨ t ∨ R)` become `(z ∨ R)` with `z ↔ (s ? t : e)`. Each gate needs four
defining clauses, so FX pays off once a gate replaces several pairs: six pairs
save two clauses overall. The clauses can be original or learned. The method
follows *Factoring Learned Clauses*, which compares ordinary (AND) factoring
with XOR/ITE factoring for each candidate and prefers XOR/ITE on ties.

The `tactix` command line runs FX by default; set `TACTIX_FACTOR_FX=0` to turn
it off. In the library it is off unless you set `TACTIX_FACTOR_FX` to `1`
through `tactix_set_default_option`, `tactix_ipasir_set_default_option`, or
Python's `set_default_option`. These settings tune it:

| Setting | Values | Default |
| --- | --- | ---: |
| `TACTIX_FACTOR_FX_GATES` | 1 XOR, 2 ITE, 3 both | 3 |
| `TACTIX_FACTOR_FX_SCOPE` | 0 irredundant, 1 redundant, 2 all clauses | 2 |
| `TACTIX_FACTOR_FX_MAXIMUM_CLAUSE_SIZE` | largest clause considered, at least 3 | 20 |
| `TACTIX_FACTOR_FX_MINIMUM_REDUCTION` | fewest clauses a factoring must save | 1 |
| `TACTIX_FACTOR_FX_EFFORT_FLOOR` | effort floor after a success, per mille | 75 |

An invalid value falls back to the default, and an effort floor of 0 uses the
ordinary `Factor` budget. A strategy can choose these settings per invocation
with a `TACTIX_ONLINE_PARAMETERS_FACTOR_FX` profile on `Factor`, or run a single
step with `tactix_factor_fx`, which returns the new variable when it succeeds.

## Startup refutations

Some formulas can be refuted by an argument that is easy to state but very hard
for resolution, such as a counting or parity argument. Tactix tries a few of
these before any other rule touches the formula, each within its own work
limit, and writes a pseudo-Boolean proof when one succeeds. Custom strategies
can apply them as `Lucky` instances.

- **Matching counts** (`TACTIX_LUCKY_STARTUP_MATCHING_COUNT`) apply when there
  are more disjoint at-least-one constraints than at-most-one pools covering
  their literals. Three independent demands, for instance, cannot be met from
  two pools that each supply only one choice.
- **Parity** (`TACTIX_LUCKY_STARTUP_PARITY`) finds complete XOR encodings whose
  sum is inconsistent. `TACTIX_PARITY_REFUTATION_MAXIMUM_ARITY` sets the
  largest XOR it considers, from 2 to 16 (8 on the command line, 4 in the
  library). XORs wider than 8 require clauses of uniform width and a run that
  writes no proof or a PBP proof.
- **Affine quotient** (`TACTIX_LUCKY_STARTUP_AFFINE_QUOTIENT`) groups two or
  three variables that appear in the same clauses and whose assignments leave
  only two distinct residual formulas. It then solves the resulting parity
  system, which either yields a model or refutes the formula.

The command line enables matching counts and the affine quotient. Set
`TACTIX_STARTUP_MATCHING_COUNT=0` or `TACTIX_STARTUP_AFFINE_QUOTIENT=0` to turn
them off; in the library, set them to `1` with `tactix_set_default_option` to
turn them on.
