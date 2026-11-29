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
`gzip` or `xz` command. The `s` line gives
the status. On SAT, the `v` lines list signed DIMACS literals, ending with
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
[reproducing a run](reference/experiments.md#time-limits) for wall-clock limits.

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
`curl`, `xz`, and `tar`. It retrieves VeriPB from the LymphoSAT package. You can solve and generate a proof on another
platform and copy the CNF and proof to the checker machine. Model checking
uses Python and needs no external checker setup.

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

## Proof format reference

- Automatic mode starts with binary DSR and switches to pseudo-Boolean proof
  (PBP) when needed. `--dsr` and `--pbp` fix the format. Add `--no-binary`
  for text DSR.
- The [setup script](../tools/checkers/setup.sh) installs pinned checkers.
  The [proof oracle](../tools/bench/proof_oracle.py) detects the proof format
  and uses VeriPB and CakePB for PBP, or drat-trim and CakeLPR or dsr-trim
  and Trestle for DSR.
- Automatic mode can change format within one solve. Fixed `--dsr` skips
  wide startup parity refutations and can require a second solve to
  certify a startup counting refutation. See the [checking pipeline and
  follow-on behavior](reference/proofs.md).
- Try a native DSR proof and its checker with the
  [pigeonhole fixture](../examples/cnf/README.md#try-them).

Run `build/release/tactix --help` for options. See
[advanced techniques](extended-resolution.md) for the ER and XOR/ITE
factoring switches.
