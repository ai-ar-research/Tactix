# Running Tactix

## Build

Tactix needs a C++20 compiler (GCC 13+, Clang 18+ or Apple Clang 15+),
CMake 3.25+ and zlib.

```sh
git clone https://github.com/ai-ar-research/Tactix.git
cd Tactix
cmake --preset release
cmake --build --preset release --parallel 8
```

This builds the solver, `build/release/tactix`, and the example strategies in
`build/release/examples/`. Set `--parallel` to the number of build jobs your
machine can run.

## Solve a formula

```sh
build/release/tactix formula.cnf
```

The input is DIMACS CNF; `.gz` and `.xz` files are decompressed on the fly. The
answer follows the SAT Competition format:

| Output | Exit code | Meaning |
|---|---|---|
| `s SATISFIABLE`, then `v` lines | 10 | satisfiable; the `v` lines give a satisfying assignment |
| `s UNSATISFIABLE` | 20 | unsatisfiable |
| `s UNKNOWN` | 0 | stopped before an answer |

Lines starting with `c` are statistics; `-q` hides most of them. Tactix has no
time limit of its own: `timeout 600 build/release/tactix ...` stops it with
`s UNKNOWN`.

Two techniques that introduce new variables are on by default:

- **FX** (XOR/ITE factoring) replaces clause pairs that share a remainder and
  differ by an XOR or if-then-else pattern over two literals with one clause
  over a fresh variable defined as that gate.
- **ER** (extended resolution) looks for pairs of learned clauses `h1 ∨ T` and
  `h2 ∨ T` that share a tail `T`. When the same heads recur across several
  tails, it defines a fresh variable `z ↔ ¬h1 ∨ ¬h2` and replaces each pair by
  the single clause `¬z ∨ T`.

Set `TACTIX_FACTOR_FX=0` in the environment to turn FX off, and pass
`--er=off` to turn ER off (`--er` publishes definitions eagerly instead).
[extended-resolution.md](extended-resolution.md) explains both.
`tactix --help` lists every option.

## Write a proof

To get a proof when the answer is UNSAT, give a second file name:

```sh
build/release/tactix formula.cnf proof
```

By default Tactix writes the proof in binary DSR, a clausal format that extends
DRAT with substitution redundancy so that steps such as symmetry breaking can be
checked too. Some of Tactix's reasoning is much more compact in pseudo-Boolean
form, so in three cases it switches, once and for the rest of the run, to PBP,
the proof format of the VeriPB checker: when a startup algebraic argument
refutes the formula, when parity reasoning has already cost 10 MB of DSR, or
when a step has no DSR form. A `c proof-route` line tells you which format you
got, for example `c proof-route dsr-cake_lpr`.

You can also fix the format: `--pbp` always writes PBP and `--dsr` always writes
DSR, and `--no-binary` writes DSR as text. One case needs care. A startup
counting refutation has no practical DSR form, so under `--dsr` Tactix solves
the original formula a second time without it and writes the DSR proof from
that run, reporting it on `c follow-on` lines. If that second solve is
interrupted, there is no answer.

Writing a proof never changes the search: Tactix takes exactly the same steps
with no proof and in every format. The format only affects what is written, how
long checking takes and, under `--dsr`, the time of the follow-on solve.

## Check a proof

Checking needs Python 3.9+ and external checkers. Build the checkers once into
`tools/checkers/bin/`, then check a proof against the original formula:

```sh
tools/checkers/setup.sh
python3 tools/bench/proof_oracle.py check formula.cnf proof   # s VERIFIED UNSAT
```

The script detects the format. It checks PBP with VeriPB and CakePB, and DSR
with drat-trim and CakeLPR or with dsr-trim and Trestle. `setup.sh` pins each
checker's version and applies `tools/checkers/patches/`; the drat-trim patch
finds RAT candidates by occurrence and produces the same LRAT as upstream.

The checkers need Linux x86-64 (VeriPB's binary and CakePB require it). To
check a proof made on macOS, copy it and the original CNF to such a machine.
The native `dsr-transport` helper, which converts DSR to DRAT, is built only on
Linux; elsewhere a Python fallback converts. Conversion alone does not verify a
proof.

## Check a satisfying assignment

This needs no external checkers:

```sh
build/release/tactix formula.cnf > out.txt
python3 tools/fuzz/checkmodel formula.cnf out.txt
```

A build with tests enabled writes three small formulas to
`build/release/examples/cnf/`; [`examples/cnf/`](../examples/cnf/) lists their
expected answers and how to generate them without a build.

## Run a set of formulas

```sh
for f in my-formulas/*.cnf; do
  timeout 600 build/release/tactix -q "$f" proof > out.txt
  case $? in
    10) python3 tools/fuzz/checkmodel "$f" out.txt ;;
    20) python3 tools/bench/proof_oracle.py check "$f" proof ;;
    *)  echo "$f: no answer" ;;
  esac
done
```

## Other strategies

The example strategies in `build/release/examples/` run the same way but read
uncompressed DIMACS only. [strategies.md](strategies.md) shows how to write
your own.
