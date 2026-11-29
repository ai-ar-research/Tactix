# What the proof checker verifies

Give `proof_oracle.py check` the original CNF and the proof file. The oracle
selects a checker from the proof's contents. The solver's `c proof-route` line
describes the output it wrote. Acceptance comes from the checker pipeline.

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
reformatting of the original CNF, and the wrapper's interpretation of the checker's verdict. The elaborator supplies the evidence
the final checker consumes. In the PBP route, VeriPB runs in CNF mode and
CakePB reads the CNF and the elaborated proof. The wrapper supplies DIMACS to
both tools.

For an artifact, record the checker revisions and patches as well as the
CNF and proof hashes. The setup pins a patched Trestle build. The standard
witnessed route passes text LSR to it. The [binary parser patch](../../tools/checkers/patches/trestle-03ac9418-binary-lsr.patch)
adds a separate binary input path and delegates the proof steps to Trestle's
line checker. The standard route uses the text reader even when the solver's
DSR output is binary. The [checker setup](../../tools/checkers/setup.sh) and
[oracle source](../../tools/bench/proof_oracle.py) specify the actual pipeline.

## Fixed DSR and startup counting

In automatic mode Tactix starts with DSR when the output can support it.
A startup refutation written directly in PBP, a parity proof that has
reached the DSR parity budget (10 MB by default), or an event that has no
DSR spelling can switch the output to PBP for the rest of the run.

Counting refutations include matching counts and count-preservation checks.
The startup affine quotient can take the same certificate path. With the shipped defaults, `tseitin-40.cnf` uses PBP in automatic mode.
With `--dsr` it produces a witness-free DSR proof of the same parity
contradiction in one solve. The `pigeonhole-9-8.cnf` fixture uses witnessed
DSR with `--dsr`.
If you require `--dsr`, the CLI runs the original formula again using the
same strategy settings with startup counting disabled. Other settings such
as extended resolution and XOR/ITE factoring carry over. This second
solve supplies the DSR certificate. The CLI reports UNSAT once the second
solve completes the proof. A non-quiet run prints `c follow-on` lines with
the second solve's work and time. Measure total wall time around the
command when comparing with automatic mode, with or without those lines.
An interrupted follow-on yields `s UNKNOWN`. An unexpected follow-on failure
is an error.

In a plain C client, a fixed DSR attachment has the same obligation to
produce a certificate before returning UNSAT. The follow-on uses the library
default strategy, with process environment settings and the session's
default-option overrides. The library builds a fresh solver for that run.
Report the custom opening and default-strategy follow-on together if you
measure the command as a certified strategy. Failure to supply a refutation
exits the host process with status 1. See the
[C proof-format contract](../../include/tactix.h#L51-L63).
