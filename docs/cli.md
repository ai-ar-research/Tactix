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

```sh
build/release/tactix "$cnf/random3sat-sat.cnf" > sat.out
echo "$?"                             # 10
sed -n '/^[sv] /p' sat.out             # s SATISFIABLE, followed by v lines

build/release/tactix "$cnf/tseitin-40.cnf"
echo "$?"                             # 20
```

Tactix reads DIMACS CNF and accepts `.gz` and `.xz` inputs. The `s` line gives
the status. On SAT, the `v` lines list signed DIMACS literals, ending with
`0`. A positive literal sets its variable true and a negative one sets it
false. Use `-q` to hide most of the `c` comment lines.

| Status line | Exit code | Meaning |
| --- | ---: | --- |
| `s SATISFIABLE` | 10 | A satisfying assignment was found. |
| `s UNSATISFIABLE` | 20 | The formula is unsatisfiable. |
| `s UNKNOWN` | 0 | The run stopped without an answer. |

A frontend error, such as an invalid input file, can also print `s UNKNOWN`
and exit with code 1. Look at stderr for the cause. See
[reproducing a run](reference/experiments.md#time-limits) for wall-clock limits.

## Check a model

Pass the original CNF and the saved solver output to the [model checker](../tools/fuzz/checkmodel).

```sh
python3 tools/fuzz/checkmodel "$cnf/random3sat-sat.cnf" sat.out
```

A valid assignment prints a line beginning with `checkmodel: OK` and exits 0.

## Generate a proof

Give the solver a second path to save a proof on UNSAT. This fixture takes
the pseudo-Boolean proof route.

```sh
build/release/tactix "$cnf/tseitin-40.cnf" tseitin.proof
echo "$?"                             # 20
```

Look for `s UNSATISFIABLE` and `c proof-route pbp` in the output.

## Check a proof

The complete checker setup targets Linux x86-64. A fresh setup needs
network access, Git, a C compiler, Make, and Lean's `lake` to build
Trestle. It downloads pinned sources and a prebuilt VeriPB executable, then
runs checker self-tests. You can solve and generate a proof on another
platform and copy the CNF and proof to the checker machine. Model checking
uses Python and needs no external checker setup.

```sh
tools/checkers/setup.sh
python3 tools/bench/proof_oracle.py check "$cnf/tseitin-40.cnf" tseitin.proof
```

A checked proof prints `s VERIFIED UNSAT` and exits 0. Give both model and
proof checkers the uncompressed DIMACS input, even if the solver read a
compressed copy.

## Proof format reference

- Automatic mode starts with binary DSR and switches to pseudo-Boolean proof
  (PBP) when needed. `--dsr` and `--pbp` fix the format. Add `--no-binary`
  for text DSR.
- The [setup script](../tools/checkers/setup.sh) installs pinned checkers.
  The [proof oracle](../tools/bench/proof_oracle.py) detects the proof format
  and uses VeriPB and CakePB for PBP, or drat-trim and CakeLPR or dsr-trim
  and Trestle for DSR.
- A startup counting refutation can require PBP. With `--dsr`, a second
  solve produces the DSR certificate. See the [checking pipeline and
  follow-on behavior](reference/proofs.md).
- Try a native DSR proof and its checker with the
  [pigeonhole fixture](../examples/cnf/README.md#try-them).

Run `build/release/tactix --help` for options. See
[advanced techniques](extended-resolution.md) for the ER and XOR/ITE
factoring switches.
