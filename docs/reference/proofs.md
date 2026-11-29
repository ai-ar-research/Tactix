# What the proof checker verifies

Give `proof_oracle.py check` the original CNF and the proof file. The oracle
selects a checker from the proof's contents. The solver's `c proof-route` line
describes the output it wrote. Acceptance comes from the checker pipeline.

| Proof contents | Elaboration | Final checker |
| --- | --- | --- |
| DSR without substitution witnesses | Translate to DRAT and use drat-trim to produce LRAT | CakeLPR |
| DSR with substitution witnesses | Use dsr-trim to produce LSR and expand binary LSR to text when needed | Trestle (`srcheck`) |
| Pseudo-Boolean proof (PBP) | Use VeriPB to produce a kernel proof | CakePB |

The final checker checks the elaborated proof against a checker-compatible
spelling of the CNF. Elaboration supplies checkable evidence. For example,
on duplicate-literal inputs the wrapper adjusts LRAT hints and CakeLPR checks
the resulting proof. To interpret `s VERIFIED UNSAT` as a result about your
source file, the wrapper must supply the right formula and interpret the
checker result correctly. It preserves the sequence of clauses and literals
and may declare one unused variable when the input declares zero.

For an artifact, record the checker revisions and patches as well as the
CNF and proof hashes. The setup pins a patched Trestle build. The standard
witnessed route passes text LSR to it. The [binary parser patch](../../tools/checkers/patches/trestle-03ac9418-binary-lsr.patch)
adds a separate binary input path and delegates the proof steps to Trestle's
line checker. The [checker setup](../../tools/checkers/setup.sh) and
[oracle source](../../tools/bench/proof_oracle.py) specify the actual pipeline.

## Fixed DSR and startup counting

In automatic mode Tactix can emit PBP for a startup counting refutation.
If you require `--dsr`, the CLI runs the original formula again using its
configured default strategy with startup counting disabled. This second
solve supplies the DSR certificate. The CLI reports UNSAT once the second
solve completes the proof. The `c follow-on` lines record its work and time.
Report total wall time across both solves when comparing with automatic mode.
An interrupted follow-on yields `s UNKNOWN`. An unexpected follow-on failure
is an error.
