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
Trace the [schedule on the CLI](cli.md#schedule-optional-reasoning) or use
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

For graph labeling, the plan applies to each slice of the authenticated
constructor. Each stage has its own work limit plus a publication allowance.
Window search also has a per-call limit. The controller respects any tighter
per-slice caller limit before scaling the grant. A reduced grant returns control after
one slice, keeping the next stage or Window cursor for a later eligible root.
An unchanged Window that cannot pay for its next step also yields. If
that limit persists, later stages can remain pending. Grants cover
publication too, so a short slice can run out of work before publishing
a candidate. The controller records total grants and cost once per run.
There is no planner callback between slices.

### Drive the strategy with a persistent plan

Pass a [planner](../include/tactix_plan.h) to the built-in
`tactix_solve_planned` or the example's `tactix_default_solve_planned`.
The same callback works in both. This C policy waits for a natural
full restart, then uses saved phases and caps Walk at half its usual
allowance if Walk has already spent work without publishing a result.
Use it to test a handoff. Keeping saved phases for the rest of a solve
can disable useful guidance and lead to timeouts. An empty plan keeps
the native phase policy.

```c
#include "tactix.h"
#include "tactix_schedule.h"
#include <stddef.h>

static int choose(void *state, const tactix_observation *o, tactix_plan *next) {
    (void)state;
    if (!next) return 1;  /* Final observation. */
    const tactix_schedule *s = o->history;
    if (s->full_restarts) {
        next->search.phase = TACTIX_PHASE_SAVED;
        const tactix_schedule_account *walk = &s->accounts[TACTIX_SCHED_WALK];
        next->arm[TACTIX_SCHED_WALK].effort =
            walk->work && !walk->publications ? 500 : 0;
    }
    return 1;
}

int solve_with_plan(tactix *solver) {
    const tactix_planner planner = {NULL, choose, NULL, 0, TACTIX_VIEW_FULL};
    return tactix_solve_planned(solver, &planner);
}
```

Initialize the entire planner, including its trailing `view` field.
`TACTIX_VIEW_FULL` (zero) collects all fields. A planner using only
progress and history can select `TACTIX_VIEW_PROGRESS` for the whole
solve. This skips counting binary clauses and querying the legal
action masks. In this view `clauses`, `applicable` and `lucky` are
unavailable and set to zero. Check `o->view` before interpreting
these fields. Either view permits the same requests. The executor
checks the actual guards before acting. Recompile clients built
against earlier drafts of the planner interface.

The strategy asks once at entry. It can ask again at a propagated
full restart after new conflicts and enough search ticks. Set
`review_ticks` to change the minimum interval. Zero inherits the
strategy's work reference. Partial restarts preserve the trail prefix
and never call the planner. Unchanged settings keep their clocks and
history. On resuming search, `search.branch` chooses native switching,
VMTF or EVSIDS. Restart and phase guidance can change independently.
A new choice does not force a restart or discard retained theory state.

The phase choice also applies to the temporary assignment before Walk.
Saved guidance ignores a target even in stable mode. Target guidance
consults it even in focused mode, falling back to the saved phase.
A zero in a phase rotation uses the saved phase. A client driving
warmup directly can use `tactix_schedule_warmup` to select the
`TACTIX_SUPPORT_WARMUP` argument for the installed profile.

The callback gets a copy of the current plan. Return nonzero to accept
it. A zero-initialized plan inherits the configured solver. Read
`applicable` and `lucky` as snapshots of current guards. At entry
`native_due.eliminate` is `UINT64_MAX` until preprocessing establishes
the first search deadline. Check for this sentinel before arithmetic.
The executor checks legality and current resources again on use.

* Set an arm's `after_conflicts` to defer it. Use `request` for a
  one-shot early Probe, Eliminate or Rephase invitation. A legal
  startup Probe can consume the request. Mandatory propagation
  and the reduction boundary still apply.
* Higher `priority` wins among simultaneous offers. A positive
  search priority defers lower-ranked arms. Ranking Walk above
  Rephase requests Walk in the next eligible Rephase slot.
* Set `effort` to -1 to defer, 0 to inherit or 1 through 1,000
  for a cap in parts per thousand of the native allowance.
  Indivisible actions run whole or wait.
* To control a configured inprocessing rule, look up its ID before
  solving. Start at zero and stop before `tactix_rule_count()`.
  Compare `tactix_rule_name(id)` with the desired name. Only use
  `next->rule[id]` for a match with `id < TACTIX_PLAN_RULES`.
  Repeated occurrences share this directive. Priorities reorder
  independent steps only. Follow-ups, paired meters and the BVE
  growth schedule keep their dependencies.
* Use `omit_lucky` and `lucky_priority` within the original and
  imported startup windows. Bit `TACTIX_PLAN_CASCADE` is the
  optional Lucky cascade. An explicit program can still request
  a legal constructor.
* For specialized actions, supply a menu of `tactix_root_work`.
  Each entry names a configured online executor with root steps
  or an exact extension definition. `program` selects a one-based
  entry and `advances` bounds calls per eligible root. Zero pauses
  work. A partial program retains its cursor and step budgets.
  An exhausted, stale or stalled request needs a fresh selection.
  Each new definition requires its own request. Inspect `history->last`
  for the step, work unit, outcome and any new extension variable.

Keep the planner, menu and executors alive through the call. Never
reenter the solver from the callback. Copy observations and the
history they reference before returning if you need them later.
On the final notification the output pointer is null and
`o->verdict` gives the result. A rejected or malformed plan
returns UNKNOWN. No training or inference runs inside propagation
or a branching decision.

### Learn from a solve without changing the schedule

The example client accepts `--forecast` with either executor and
uses the progress view.

```sh
cmake --build --preset release --target tactix-default
build/release/examples/tactix-default --forecast input.cnf
build/release/examples/tactix-default --reference --forecast input.cnf
```

The [planner](../examples/default_strategy/forecast.h) learns during one
solve. It leaves the plan intact and prints `c forecast` lines at the end.
It reads no timer or proof and runs only at existing plan reviews.
The first interval includes startup and the last may end in interruption
or a verdict. Both are excluded.

* **Arm** rows use the [arm id](../include/tactix_plan.h), the publication
  flag and fitted cost in search ticks. Costs include nested actions.
  Adding Probe and Factor, for example, would count some work twice.
* **Rule** rows use the rule's effect flag and its own work meter.
  Compare work only within the same rule. A change to the formula
  may have little effect on subsequent search.
* **Search** rows use `stable=0` for focused and `stable=1` for stable.
  A hit means at least one new level-zero assignment between reviews
  without an intervening optional action or mode change. Each sample
  spans a variable number of search ticks and may include many restarts.

For an arm or rule, a sample requires exactly one call with positive
work in that series between reviews. The report lists excluded
`batches`, `batched_calls` and `unpaid` single calls. The forecasts
describe that sample population. Frequent actions may often be batched.

`probability` estimates the next hit as `(hits + 0.5) / (samples + 1)`.
`mean` is work per sample. Starting with the second sample, the client
scores the previous prediction before updating it. Smaller `brier`
(mean squared probability error) and `mae` (mean absolute work error)
are better. These scores cannot establish what a different allowance or
phase choice would have achieved. The forecasts do not steer the solver.

### Use the scheduling operations directly

Zero-initialize one `tactix_schedule` per solver. Set `minimum` in
search ticks for the default review interval. Mark startup with
`startup = 1`. Use `tactix_schedule_review` at entry when planning
and `tactix_schedule_start_search` at the end of preprocessing.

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
   For a pass with nested actions, open it with
   `tactix_schedule_begin_phase` and complete it on every exit.
   This charges nested work once against the search interval.
4. Record the retained prefix with `tactix_schedule_resume`. At
   a safe full restart use `tactix_schedule_checkpoint` to decide
   whether to call `tactix_schedule_review`. Install a replacement
   before running further services. Each guard remains live.

The controller reports estimated costs in fitted search ticks.
A Walk step and a resolution have different prices. The caller can
inspect work, publications and the next search interval in the
account for each action. Actions performed together share that
interval. The controller compares ticks per conflict against earlier
intervals in the same mode. The default policy keeps its own clocks
and allowances regardless of this estimate.

When comparing policies offline, distinguish a requested change,
a changed rule grant and a change in work. Match the actions before
the intervention and the search mode, conflict interval and other
contributors to the subsequent observation. The same actions can
produce different feedback when one policy closes the interval at
an earlier restart. A single observation cannot tell you how
search would have progressed with a different grant.

Exhausting a Factor allowance can leave unvisited seeds marked for the
next pass. A pass with no publication can still advance that queue.
The controller preserves the ordinary ceiling and decides separately
whether to admit FX. When both are offered, ranking Factor above FX
defers FX for that dose. Setting FX effort to -1 also defers it.
Set `factor_preview` on a plan to enable estimates after search starts.
The preview flag does not enable FX. For a dose with `preview` set, add
`TACTIX_FACTOR_DOSE_PREVIEW` to the begin operation. An abandoned
growth step funds a read-only estimate in the next sweep. Its mean
cost per column determines when to try. The executor skips matching
only if the exact watch degrees prove the count would be discarded
before candidate selection. The same logical charge still protects
the seed queue, FX and any earlier profitable prefix. The planner
prices executed work, including unsuccessful estimates.

An ER batch uses one grant for its entire census. A planner can set
`er_smaller_row` to bound the work of each intersection.
When the ER plan sets `smaller_row`, pass
`TACTIX_CONFLICT_ER_SMALLER_ROW` to `TACTIX_SUPPORT_CONFLICT_ER_BATCH`.
The executor then bounds lookups by the smaller live row for each pair.
It checks literal equality on every possible match and publishes the
surviving pairs in the same order in both directions.

The state contains values only. To compare two choices, copy the controller
and use the same progress, offers and native allowances. Selection and
settlement can change the copy. Observations and decisions are separate
from applying a rule, so an experimental planner can evaluate legal choices
without modifying the solver. To keep search deterministic, base proposals
on these observations and exclude wall time and proof data.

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
