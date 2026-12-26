# Run Tactix

From the repository root, build the solver and generate the example formulas.
You need CMake 3.25+, a C++20 toolchain (GCC 13+, Clang 18+ or Apple Clang 15+),
zlib development headers and Python 3.9+ for the example and checking scripts.

```sh
cmake --preset release
cmake --build --preset release --parallel 8 --target tactix example_cnfs
cnf=build/release/examples/cnf
```

## Solve a SAT and an UNSAT formula

The build generated the fixtures below. To write your own DIMACS CNF,
start with `p cnf VARIABLES CLAUSES`. Each clause is a disjunction of
signed literals, ending in `0`. The formula is the conjunction of the
clauses. Here is `(x1 ∨ x2) ∧ ¬x1`.

```dimacs
p cnf 2 2
1 2 0
-1 0
```

Capture the solver's exit status explicitly. This also works in a shell
running with `set -e`, because the SAT and UNSAT codes are nonzero.

```sh
status=0
build/release/tactix "$cnf/random3sat-sat.cnf" > sat.out || status=$?
test "$status" -eq 10
sed -n '/^[sv] /p' sat.out

status=0
build/release/tactix "$cnf/tseitin-40.cnf" || status=$?
test "$status" -eq 20
```

Tactix reads DIMACS CNF. For `.gz` or `.xz` input it uses the corresponding
`gzip` or `xz` command. The `s` line gives the status. On SAT, the
`v` lines list signed DIMACS literals, ending with
`0`. A positive literal sets its variable true and a negative one sets it
false. Use `-q` to hide most of the `c` comment lines.

| Status line | Exit code | Meaning |
| --- | ---: | --- |
| `s SATISFIABLE` | 10 | A satisfying assignment was found. |
| `s UNSATISFIABLE` | 20 | The formula is unsatisfiable. |
| `s UNKNOWN` | 0 | The run stopped without an answer. |

A frontend error, such as an invalid input file, can also print `s UNKNOWN`
and exit with code 1. Look at stderr for the cause. In a batch, dispatch on
the exact solver exit code. A result without an UNSAT verdict can leave
a partial proof file. Use the verdict and independent check to decide
whether to count a certificate. See
[time limits](#time-limits) for wall-clock limits.

## Check a model

Pass the original CNF and the saved solver output to the [model checker](../tools/fuzz/checkmodel).

```sh
python3 tools/fuzz/checkmodel "$cnf/random3sat-sat.cnf" sat.out
```

The checker reads the `v` lines and tests the clauses in the supplied CNF.
A valid assignment prints `checkmodel: OK` and exits 0. Use the uncompressed
CNF from the same run. An assignment can satisfy more than one formula, so
keep the input and output paired.

## Generate a proof

Give the solver a second path to save a proof on UNSAT. With the shipped
defaults this fixture takes the pseudo-Boolean proof route.

```sh
status=0
build/release/tactix "$cnf/tseitin-40.cnf" tseitin.proof || status=$?
test "$status" -eq 20
```

Look for `s UNSATISFIABLE` and `c proof-route pbp` in the output.

## Check a proof

The complete checker setup targets Linux x86-64. A fresh setup needs
network access, Git, a C toolchain, Make, Python 3, and Lean's `lake` to build
Trestle. It fetches the pinned checker sources and the Lean build cache.
If the VeriPB executable and its archive are both absent, the
[competition-archive fetcher](../tools/solvers/fetch-winners.sh) also needs
`curl`, `xz`, and `tar`. It retrieves VeriPB from the LymphoSAT package.
You can solve and generate a proof on another platform and copy the CNF
and proof to the checker machine. Model checking uses Python and needs
no external checker setup.

```sh
tools/checkers/setup.sh
python3 tools/bench/proof_oracle.py check "$cnf/tseitin-40.cnf" tseitin.proof
```

A successful setup includes `RAT self-test OK`, `PBP self-test OK`, and
`DSR self-test OK`. The separate Kissat integration self-test may be
skipped if Kissat is absent. The proof command prints `s VERIFIED UNSAT`
and exits 0 when the proof checks.

Use plain DIMACS with one correct header, literal numbers within the
declared range, and a zero after every clause. The solver tolerates some
deviations, such as an inaccurate clause count or a missing final zero.
If the oracle reports a missing header, mismatched count, or other DIMACS
error, it could not prepare the input. Depending on the proof route, the
message can start with `FAIL: cnf` or `FAIL: route`. Correct the input and
regenerate the certificate for that file.

### What the proof checker verifies

The [proof oracle](../tools/bench/proof_oracle.py) selects a checker from the
proof file's contents. The solver and oracle use different names for the
clausal routes.

Deletion substitution redundancy (DSR) records clause additions and deletions.
A substitution witness tells the checker how an assignment can be mapped to
satisfy an added clause while preserving satisfiability. Linear substitution
redundancy (LSR) adds hints the checker can follow. DRAT and LRAT are related
clausal formats, with LRAT supplying explicit hints. Pseudo-Boolean proofs
reason with integer inequalities over Boolean variables.

| Solver's `c proof-route` | Oracle's `c route` | Elaboration | Final checker |
| --- | --- | --- | --- |
| `dsr-cake_lpr` | `drat` | Translate DSR without witnesses to DRAT, then use drat-trim to produce LRAT | CakeLPR |
| `dsr-trestle` | `dsr` | Use dsr-trim to produce LSR and expand binary LSR to text when needed | Trestle (`srcheck`) |
| `pbp` | `pbp` | Use VeriPB to produce a kernel proof | CakePB |

`s VERIFIED UNSAT` means the selected pipeline accepted a refutation of
the clauses in your original CNF. It checks a reformatted copy of those
clauses. For example, it can remove comments or declare one unused variable
when the header declares zero. It preserves each clause and literal in order.

The final checker is the logical acceptance step. For example, the wrapper
can adjust LRAT hints for repeated input literals, and CakeLPR checks the
adjusted proof. When identifying the trusted components for an artifact,
include the final checker's executable and input readers, the wrapper's
reformatting of the original CNF, and its interpretation of the checker's
verdict. The elaborator supplies the evidence the final checker consumes.
In the PBP route, VeriPB runs in CNF mode and CakePB reads the CNF and the
elaborated proof. The wrapper supplies DIMACS to both tools.

For an artifact, record the checker revisions and patches as well as the
CNF and proof hashes. The [checker setup](../tools/checkers/setup.sh) pins
a Trestle build with a [binary parser patch](../tools/checkers/patches/trestle-03ac9418-binary-lsr.patch)
that delegates proof steps to Trestle's line checker. The ordinary witnessed
route sends text LSR to that checker even when the solver writes binary DSR.

## Proof format reference

Automatic mode starts with binary DSR when the destination supports it.
Use `--dsr` or `--pbp` to fix the format. Add `--no-binary` for text DSR.
A startup refutation written directly in PBP, a parity proof that has
reached the DSR parity budget (10 MB by default), or an event that has no
DSR spelling can switch the output to PBP for the rest of the run.

### Fixed DSR and startup counting

Fixed DSR skips startup parity refutations above the supported clausal
width. The narrower `tseitin-40.cnf` fixture takes one solve in either
mode. Automatic mode writes PBP and `--dsr` writes witness-free DSR.
To try witnessed DSR, use the
[pigeonhole fixture](../examples/cnf/README.md#try-them) with `--dsr`.

Startup matching counts, count-preservation checks, and the affine
quotient can find refutations that need PBP. If you require `--dsr` when
this happens, the CLI solves the original formula again with the same
strategy settings and startup counting disabled. Other settings such
as extended resolution and XOR/ITE factoring carry over. This second
solve supplies the DSR certificate. The CLI reports UNSAT once the second
solve completes the proof. A non-quiet run prints `c follow-on` lines with
the second solve's work and time. Measure total wall time around the
command when comparing with automatic mode, with or without those lines.
An interrupted follow-on yields `s UNKNOWN`. An unexpected follow-on failure
is an error.

If you attach proofs in a library client, see the
[C API guide](c-api.md#attach-a-proof) for its follow-on settings.

## Configure the default strategy

Run `build/release/tactix --help` for option names, accepted values and
shipped defaults. Use lowercase words separated by hyphens on the CLI.
For C, IPASIR, Python and environment variables, replace hyphens with
underscores, uppercase the name and prefix it with `TACTIX_`. Values
use the same spelling everywhere. Switches take `1` to enable or `0` to
disable. For example, these commands select the same settings.

```sh
build/release/tactix --factor-fx=0 --conflict-er=auto formula.cnf
TACTIX_FACTOR_FX=0 TACTIX_CONFLICT_ER=auto build/release/tactix formula.cnf
```

An explicit CLI or session option overrides the environment. The last
explicit value wins. See [session options](c-api.md#configure-the-built-in-strategy)
and [extended resolution](extended-resolution.md).

### Schedule optional reasoning

`--schedule-policy=kissat` is the default. To let the controller adjust
the timing and effort of optional work during a solve, use
`--schedule-policy=adaptive`. Both policies use the same rule guards,
proof routes and branching seed.

```sh
status=0
TACTIX_SCHEDULE_TRACE=1 build/release/tactix --schedule-policy=adaptive \
  "$cnf/random3sat-sat.cnf" > adaptive.out 2>schedule.log || status=$?
test "$status" -eq 10
python3 tools/fuzz/checkmodel "$cnf/random3sat-sat.cnf" adaptive.out
head schedule.log
```

`--schedule-trace=1` also enables the diagnostic stream. Look for
`[schedule]` on standard error. A `timeline` entry shows a selection,
`decline` records a skipped opportunity, and `budget` or `rule-budget`
compares the native allowance with the grant. On an ER budget,
`smaller_row=1` bounds lookup work by the shorter row. On a Factor
budget, `preview=1` permits a read-only estimate near the limit. The
native `c factor-plan` line reports how many ticks estimates consumed
and how much matching they avoided. A `result` gives the work actually
done. A `feedback` record compares subsequent search with earlier
intervals in the same mode. The log samples frequent affine steps,
restarts and repeated policy declines. Use untraced runs for timing.

A `plan` entry marks a review. It reports the next eligible tick,
the pending action mask and the requested search configuration.
The native CLI prints `c schedule` totals and a `c plans` summary
when tracing or adapting. `reviews` includes entry. `proposals` counts
new evidence for a budget change and `applied` counts reservations.
`passed` counts actions that finished while their proposal was waiting.
`max_lag` measures the longest wait to review in search ticks.
`pending` counts proposals still waiting at exit. `c plan-declines`
counts explicit deferrals separately from adaptive skips. A solve
can finish with no opportunity to review a proposal.

A change in a plan can leave execution unchanged. For example, a
smaller Eliminate grant can leave both Strengthen and BVE at their
native limits. To check what happened, match the phase's `budget`
to the `rule-budget` entries and compare each returned meter with
its limit. Check the `result` for actual work and the `timeline` for
changes in the order or timing of actions. The `adjusted` count alone
doesn't measure work saved.

See [how to reuse the controller](strategies.md#schedule-optional-reasoning).

## Reproduce a solver run

Record the Tactix revision and build, executable, input hash, arguments,
`TACTIX_*` settings, and the resource limits used by your experiment. Record
the proof mode and the checker versions when you collect certificates. Use
the same hardware and wall-clock and memory limits across solvers. Keep
solver output, verifier output, and failures with the timing data.

### Settings and seeds

The CLI, C, IPASIR and Python share the `default` strategy settings.
XOR/ITE factoring, automatic conflict ER, startup matching counts and
the startup affine quotient are enabled. The parity arity limit is 8.
BVE uses `TACTIX_BVE_GATES_DEFAULT`, which excludes XOR recognition.

The CLI defers some solver-state allocation and discards structural
provenance events. Pass `--structural-provenance=FILE` to retain them.
The [`tactix-default` example](../examples/default_strategy/main.c) implements
the policy in C with CLI-style setup. Its `--reference`
option calls the built-in `tactix_solve`. Name the actual entry point in your
results. For a library ablation, compare two
clients with matching setup and change the specific policy you want to test.

The built-in branching seed is 0. The CLI offers no option for that
seed. Set `branching.random_seed` on the handle when you
[configure CDCL episodes](c-api.md#configure-search-episodes). Always record any seeds controlled by your own code.
Use `TACTIX_STRATEGY_CONFIG=1` on a non-quiet CLI run to print the default
policy's configuration. Keep the `c strategy-config` line with the command
and environment. Check repeatability on the exact build and mode you plan
to report. Archive hashes of the proof files actually checked.

### Measure solving and checking

Run a **solver-only** comparison without certificate output, or a
**certificate-producing** comparison with proof output enabled throughout.
In the second comparison, time the complete solver command, including
writing the proof and any [DSR follow-on](#fixed-dsr-and-startup-counting).
Some proof modes also change which startup actions are available. A
difference between the two wall times can include a different search.

Time independent checking separately, from preparing the checker input
through elaboration and the final check. Report the route with each time,
or break down summaries by route. Use the
[route mapping](#what-the-proof-checker-verifies) to compare the solver and
checker labels. Investigate any mismatch before scoring the run. Describe
the whole checker pipeline and identify its final checker.

PAR-2 is the mean per-instance cost. Use the measured time for a solved
instance and twice the cutoff for an unsolved one. Specify whether a solve
requires successful verification. Keep timeouts and verification failures
visible in the results. In a certificate-producing comparison, count the
complete command against the solver cutoff. The follow-on timing in the
solver log is useful for diagnosing that command's total cost. See the
[benchmark tools](../tools/bench/README.md) for the repository runner.

### Time limits

Set a wall-clock limit outside the CLI. For example, with GNU `timeout`:

```sh
timeout 60s build/release/tactix formula.cnf > solver.out
```

On timeout, the wrapper normally exits 124. Record that separately from the
solver's exit codes. Treat frontend and proof I/O errors as errors and keep
stderr. Tactix handles SIGTERM and can report `s UNKNOWN` after an interrupted
solve. A client implementing its own search schedule can also
bound a [CDCL episode](c-api.md#run-built-in-search-in-episodes) in conflicts.
