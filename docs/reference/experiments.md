# Reproduce a solver run

Record the Tactix revision and build, executable, input hash, arguments,
`TACTIX_*` settings, and the resource limits used by your experiment. Record
the proof mode and the checker versions when you collect certificates. Use
the same wall-clock budget across solvers and measure proof checking
separately from the solver command.

## Settings and seeds

`tactix` and the C library use the same default-policy engine. Their entry
points choose different initial settings. The CLI enables XOR/ITE factoring,
automatic extended resolution on learned clauses, startup matching counts,
and the startup affine quotient. It considers startup parity equations of
arity up to 8. The plain C library starts with those optional features
disabled and a parity arity limit of 4. See the
[feature guide](../extended-resolution.md) for the option names.

Both entry points read the process environment for supported strategy
settings. In a library client, `tactix_set_default_option` takes precedence
for the named setting. IPASIR's default strategy starts from library
settings and can be configured with `tactix_ipasir_set_default_option`.
Python's default session uses that IPASIR frontend. The
[`tactix-default` example](../../examples/default_strategy/main.c) sets
the CLI defaults for the startup and factoring options described here.
Name the actual executable or library entry point in your experiment.

The shipped default branching configuration uses seed 0. The CLI has no
general seed flag. Record any seeds used by your own strategy separately.
Set `TACTIX_STRATEGY_CONFIG=1` on a non-quiet CLI run to print the strategy
configuration as a `c strategy-config` line. For an artifact, record the
observed verdicts and hash the proof files you actually use. Timing output
and interrupted runs depend on the execution environment.

## Time limits

Set a wall-clock limit outside the CLI. For example, with GNU `timeout`:

```sh
timeout 60s build/release/tactix formula.cnf > solver.out
```

On timeout, the wrapper normally exits 124. Record that separately from the
solver's exit codes. Tactix handles SIGTERM and can report `s UNKNOWN` after
an interrupted solve. A client implementing its own search schedule can also
bound a [CDCL episode](../c-api.md#run-built-in-search-in-episodes) in conflicts.
