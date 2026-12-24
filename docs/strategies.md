# Write a strategy

A Tactix strategy decides which rules to run and when. It works on a partial
assignment. A decision guesses a value and opens a new decision level.
Propagation adds values forced by the clauses under that assignment. Level
0 is the *root*, where no guesses are active. Conflict-driven clause
learning (CDCL) learns a clause from a contradiction and uses it to resume
at an earlier level.

You can control the solver at several levels.

- [Customize the opening](#customize-the-opening) by running your own rules
  at the root (decision level 0), then using `tactix_solve` to finish.
- [Interleave inprocessing with CDCL](#interleave-inprocessing-with-cdcl) by
  running built-in search in episodes and doing your own simplification
  between them.
- [Drive search rule by rule](#schedule-search-and-root-work) to choose
  decisions, propagation, conflict analysis, restarts and root work yourself.

## Customize the opening

Use the [C API](c-api.md#find-and-apply-rules) to find and run rules at the
root. Propagate new units as you go, return any verdict the opening finds,
and call `tactix_solve` if the formula is still undecided. Use
`tactix_set_default_option` to configure the built-in strategy before the
handoff. The [C API guide](c-api.md#configure-the-built-in-strategy)
lists option names and shows how to check what the solver used.

For multiplier miters, cruxmiter uses `Congruence` and `Substitute` to merge
equivalent signals, then tries `Backbone` to find forced literals. The
handoff looks like this in the [cruxmiter client](../examples/cruxmiter_policy.c).

```c
result = cruxmiter_run(&program, solver, NULL, NULL, stdout);
if (result == CRUXMITER_HANDOFF) result = tactix_solve(solver);
```

The handoff continues from the formula your opening leaves behind and can
still run ordinary preprocessing and later inprocessing. Startup
refutations have a narrower window. They check the original input before
the rule schedule begins. On an undecided formula, inspecting status or
applicability leaves that window open. Applying an ordinary rule, including
`Propagate` when it applies, closes it. Run the original-input checks first
if you want them in both arms of an opening experiment.

Cruxmiter enables `TACTIX_GUIDANCE_NATIVE` before running its opening. This
updates the built-in branching queue and scores as public rules fix, retire
or introduce variables. The handoff also works with the default publication
mode. Set native publication before the opening when you want those same
updates. See the [guidance contract](../include/tactix.h#L359-L375).

For a different opening, the [pigeonhole strategy](../examples/php_er_policy.c)
uses [extension variables and local queries](extended-resolution.md) before
handing off.

## Interleave inprocessing with CDCL

Use `tactix_cdcl_run` when you want built-in search with your own
inprocessing schedule. A return of `0` leaves the solver at a propagated
root. Choose which simplification rules to run there, then start the next
episode. Learned clauses and search schedules carry over. An episode starts
at search. Startup refutations, preprocessing and simplification between
episodes are up to your strategy. Scheduled episode restarts return all the
way to the root, while `tactix_solve` can reuse part of the assignment.
To measure what your inprocessing adds, compare matching episode loops
with and without that work.

This example tries `Vivify` at each return to the root, including when the
episode reaches the 100-conflict cap. A restart or due inprocessing pass
can end the episode sooner. Look up `vivify_id` by name and start with a
plain session at level 0. This loop can continue if `Vivify` is inapplicable
or has nothing to simplify. The rule reports a root refutation as `20`.
If you substitute a rule that returns `2`, resolve its recorded conflict
before restarting search.

```c
int solve_with_vivify(tactix *solver, int vivify_id) {
    tactix_cdcl *search = tactix_cdcl_create(solver);
    if (!search)
        return -1;

    int status;
    while ((status = tactix_cdcl_run(solver, search, 100)) == 0) {
        int result = tactix_apply(solver, vivify_id);
        if (result == 10 || result == 20) {
            status = result;
            break;
        }
    }
    tactix_cdcl_release(search);
    return status;
}
```

The [complete episode client](../tests/test_cdcl_search.c) runs both `Probe`
and `Vivify` between episodes and shows how to vary the restart policy.
See the [episode API](c-api.md#run-built-in-search-in-episodes) for stopping
conditions and settings.

## Schedule search and root work

Drive the solver one rule at a time when your strategy needs to choose
branching literals, manage learned clauses or set its own restart schedule.
Use `tactix_rules_applicable` to find legal rules for the current state and
choose what to run next.

- If a conflict is pending, run `ConflictAnalysis` to learn a clause and
  backtrack to an earlier level, or to conclude UNSAT at the root.
- If propagation is pending, one ordinary `Propagate` call follows forced
  literals until it reaches a fixpoint or detects a conflict. A return of
  `2` means analyze the recorded conflict. A root contradiction can return
  `20` directly.
- At the fixpoint, choose a value for an unassigned variable with `Decide`.
  The API can accept a decision while propagation is pending, so enforce
  this order yourself to reproduce the usual CDCL loop.
- `tactix_apply` on `Restart` performs a full restart to level 0. An explicit
  payload `k` keeps levels 0 through `k`, inclusive, and clears assignments
  above them. Both preserve learned clauses. A restart may leave propagation
  to do, so check for pending work before the next decision or root pass.
  See the [restart payload contract](../include/tactix.h#L11-L18).
- Run root-only simplification and `Walk` at level 0. After a full restart,
  propagate pending units and check rule applicability before doing root
  work. Startup refutations have tighter preconditions and need the
  original input. See [startup refutations](extended-resolution.md#startup-refutations).

For example, try `x1 = true` in `(¬x1 ∨ x2) ∧ (¬x1 ∨ ¬x2)`. Propagation
would have to make `x2` both true and false. Conflict analysis learns
`¬x1` and returns to the root. Search can continue with `x1 = false`.

## Schedule optional reasoning

The built-in strategy and the [standalone C example](../examples/default_strategy/)
use the same controller in [tactix_schedule.h](../include/tactix_schedule.h).
Select a [policy on the CLI](cli.md#schedule-optional-reasoning) or use
the [session settings](c-api.md#configure-the-built-in-strategy).

The executor owns legal actions, propagation, interruption and certificates.
It offers Rephase, Probe and Eliminate when their clocks and material
guards allow them. Walk can also run before an early search or as part of
Rephase. Root discovery, retained algebraic and graph work, factoring
(including FX) and conflict-clause extended resolution have their own
legal boundaries. The controller can give time back to CDCL. With deferred
algebraic reasons, both strategies allow decisions and propagation while
an explanation is pending. They require it before conflict analysis or
model acceptance. On a stop, they attempt to deliver it. If the stop
also interrupts delivery, they return UNKNOWN and leave the explanation
with the session. Clear the interrupt before retrying the required
`TACTIX_AFFINE_MATRIX_MATERIALIZE_REASONS` operation.

To use the controller in a strategy, zero-initialize one `tactix_schedule`
per solver. Set `adaptive` to 1 for feedback. At each decision point, do
the following.

1. Read progress with `tactix_schedule_read`. Pass the observation's
   `search` field and a bit mask of legal `TACTIX_OFFER` values to
   `tactix_schedule_select`. Resume search on `TACTIX_SCHED_SEARCH`.
2. At execution, use `tactix_schedule_budget` to turn the native effort
   into a grant in the action's own units. Use `tactix_schedule_factor`
   for the shared Factor and FX ceiling and `tactix_schedule_er` for
   a conflict-clause batch. Renew a structural discovery window with
   `tactix_schedule_renew` on progress. Keep atomic operations intact,
   including any required propagation.
3. For a completed repeatable action, give `tactix_schedule_complete`
   the choice and the before and after samples. Keep interrupted work
   with its owner. Call `tactix_schedule_settle` at search boundaries.
   Selection also settles pending feedback.

The controller uses fitted search ticks for cost comparisons. Native
rule meters can count very different operations. For instance, a Walk
step and a resolution have different prices. Adaptation looks for repeated
idle work, protects immediate results and compares subsequent ticks per
conflict with earlier search in the same mode. Actions run together share
the following search interval. After an isolated trial, the controller
restores the native allowance for the rest of the solve if the extra
search cost exceeds the predicted saving.

Exhausting a Factor allowance can leave unvisited seeds marked for the
next pass. A pass with no publication can still advance that queue.
The controller preserves the ordinary ceiling and decides separately
whether to admit FX. For a dose with `preview` set, add
`TACTIX_FACTOR_DOSE_PREVIEW` to the begin operation. An abandoned
growth step funds a read-only estimate in the next sweep. Its mean
cost per column determines when to try. The executor skips matching
only if the exact watch degrees prove the count would be discarded
before candidate selection. The same logical charge still protects
the seed queue, FX and any earlier profitable prefix. The planner
prices executed work, including unsuccessful estimates.

An ER batch uses one grant for its entire census.
When the ER plan sets `smaller_row`, pass
`TACTIX_CONFLICT_ER_SMALLER_ROW` to `TACTIX_SUPPORT_CONFLICT_ER_BATCH`.
The executor then bounds lookups by the smaller live row for each pair.
It checks literal equality on every possible match and publishes the
surviving pairs in the same order in both directions.

The state contains values only. To compare two choices, copy the controller
and use the same progress, offers and native allowances. Selection and
settlement can change the copy. Observations and decisions are separate
from applying a rule, so an experimental planner can evaluate legal choices
without modifying the solver. The supplied planner is deterministic and
uses no wall clock or proof data.

## Run the teaching examples

From the repository root, build and run the DPLL demo. It contains its own
SAT and UNSAT formulas.

```sh
cmake --preset release
cmake --build --preset release --target demo1_dpll
build/release/examples/demo1_dpll      # demo1_dpll OK
```

Read the examples in this order to see how the search loop grows.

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

## Build your own strategy

In the source tree, add your C file to `examples/` and register it in
[`examples/CMakeLists.txt`](../examples/CMakeLists.txt).

```cmake
add_executable(my-strategy my_strategy.c)
target_link_libraries(my-strategy PRIVATE tactix_lib)
```

Build it with `cmake --build --preset release --target my-strategy`.
For a separate project, use the [installed C package](c-api.md). Check your
strategy's answers against the original CNF with the
[model](cli.md#check-a-model) and [proof](cli.md#check-a-proof) checkers.

### Check a custom strategy's results

The API checks the current state before applying a rule. For example, a
root-only simplification can decline at a positive decision level. Your
schedule is responsible for progress. A sequence of legal rules can keep
restarting and never produce an answer.

The solver records how to reconstruct values that simplification removed.
A SAT verdict makes those values available for the original input variables.
Fresh helper variables stay out of the CLI model. Check the reconstructed
assignment against every original clause with the independent model checker.

For UNSAT, attach a proof before reasoning and check the resulting
certificate. Specialized actions may require a certain mode. For example,
the [wide startup parity action](../include/tactix.h#L618-L621) needs the
pseudo-Boolean path. If fixed DSR needs a
[counting follow-on](cli.md#fixed-dsr-and-startup-counting),
the checked proof certifies the original formula via that second solve.
Use automatic or PBP output to capture the custom startup counting
refutation itself. A rejected attachment returns an error, and a later
proof I/O failure can terminate a plain C run. Treat a checker failure as
a failed verification.
