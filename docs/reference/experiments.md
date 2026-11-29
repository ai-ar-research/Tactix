# Reproduce a solver run

Record the Tactix revision and build, executable, input hash, arguments,
`TACTIX_*` settings, and the resource limits used by your experiment. Record
the proof mode and the checker versions when you collect certificates. Use
the same hardware and wall-clock and memory limits across solvers. Keep
solver output, verifier output, and failures with the timing data.

## Settings and seeds

`tactix` and the C library use the same default-policy engine. Their entry
points choose different initial settings. The CLI enables XOR/ITE factoring,
automatic extended resolution on learned clauses, startup matching counts,
and the startup affine quotient. It considers startup parity equations of
arity up to 8. The plain C library starts with those optional features
disabled and a parity arity limit of 4. It also starts with all gate families
available for bounded variable elimination. The CLI uses
`TACTIX_BVE_GATES_DEFAULT`, which leaves out XOR recognition in that
particular rule. The CLI defers some solver-state allocation until it is
needed and sends structural provenance events to a discard sink. Pass
`--structural-provenance=FILE` to retain them. See the
[frontend setup](../../src/main.cpp) and [feature guide](../extended-resolution.md).

Both entry points read the process environment for supported strategy
settings. In a library client, `tactix_set_default_option` takes precedence
for the named setting. Passing `NULL` removes that override and lets the
process environment supply the value again. On the command line, prefix
the command with a setting such as `TACTIX_FACTOR_FX=0` to run that command
with XOR/ITE factoring disabled. IPASIR's default strategy starts from library
settings and can be configured with `tactix_ipasir_set_default_option`.
Python's default incremental session uses that IPASIR frontend. For
a CLI baseline, run `tactix` directly. The
[`tactix-default` example](../../examples/default_strategy/main.c) is a C
implementation of the policy with CLI-style setup. Its `--reference`
option calls `tactix_solve` instead of running the C policy. Name the
actual entry point in your results. For a library ablation, compare two
clients with matching setup and change the specific policy you want to test.

The built-in branching seed is 0. The CLI offers no option for that
seed. For CDCL episodes, [set `branching.random_seed`](configuration.md#configure-search-episodes)
on the episode handle. Always record any seeds controlled by your own code.
Use `TACTIX_STRATEGY_CONFIG=1` on a non-quiet CLI run to print the default
policy's configuration. Keep the `c strategy-config` line with the command
and environment. Check repeatability on the exact build and mode you plan
to report. Archive hashes of the proof files actually checked.

## Measure solving and checking

Run a **solver-only** comparison without certificate output, or a
**certificate-producing** comparison with proof output enabled throughout.
In the second comparison, time the complete solver command, including
writing the proof and any [DSR follow-on](proofs.md#fixed-dsr-and-startup-counting).
Some proof modes also change which startup actions are available. A
difference between the two wall times can include a different search.

Time independent checking separately, from preparing the checker input
through elaboration and the final check. Report the route with each time,
or break down summaries by route. Use the [route mapping](proofs.md) to
compare the solver and checker labels. A mismatch after applying that
mapping warrants investigation before scoring a run. Describe the checker
pipeline you actually used rather than attributing its entire time or
trusted boundary to the final checker.

PAR-2 is the mean per-instance cost. Use the measured time for a solved
instance and twice the cutoff for an unsolved one. Specify whether a solve
requires successful verification. Keep timeouts and verification failures
visible in the results. In a certificate-producing comparison, count the
complete command against the solver cutoff. The follow-on timing in the
solver log is useful for diagnosing that command's total cost. See the
[benchmark tools](../../tools/bench/README.md) for the repository runner.

## Time limits

Set a wall-clock limit outside the CLI. For example, with GNU `timeout`:

```sh
timeout 60s build/release/tactix formula.cnf > solver.out
```

On timeout, the wrapper normally exits 124. Record that separately from the
solver's exit codes. Treat frontend and proof I/O errors as errors and keep
stderr. Tactix handles SIGTERM and can report `s UNKNOWN` after an interrupted
solve. A client implementing its own search schedule can also
bound a [CDCL episode](../c-api.md#run-built-in-search-in-episodes) in conflicts.
