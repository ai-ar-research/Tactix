# What the proof checker verifies

Give `proof_oracle.py check` the original CNF and the proof file. The oracle
selects a checker from the proof's contents. The solver's `c proof-route` line
describes the output it wrote. Acceptance comes from the checker pipeline.

| Proof contents | Elaboration | Final checker |
| --- | --- | --- |
| DSR without substitution witnesses | Translate to DRAT and use drat-trim to produce LRAT | CakeLPR |
| DSR with substitution witnesses | Use dsr-trim to produce LSR and expand binary LSR to text when needed | Trestle (`srcheck`) |
| Pseudo-Boolean proof (PBP) | Use VeriPB to produce a kernel proof | CakePB |

`s VERIFIED UNSAT` means the selected pipeline accepted a refutation of
the clauses in your original CNF. It checks a reformatted copy of those
clauses. For example, it can remove comments or declare one unused variable
when the header declares zero. It preserves each clause and literal in order.

The final checker is the logical acceptance step. For example, the wrapper
can adjust LRAT hints for repeated input literals, and CakeLPR checks the
adjusted proof. When identifying the trusted components for an artifact,
include the final checker's executable and input readers, the wrapper's
translation from the original CNF to the checker input, and the wrapper's
interpretation of the checker's verdict. The elaborator supplies the evidence
the final checker consumes.

For an artifact, record the checker revisions and patches as well as the
CNF and proof hashes. The setup pins a patched Trestle build. The standard
witnessed route passes text LSR to it. The [binary parser patch](../../tools/checkers/patches/trestle-03ac9418-binary-lsr.patch)
adds a separate binary input path and delegates the proof steps to Trestle's
line checker. The [checker setup](../../tools/checkers/setup.sh) and
[oracle source](../../tools/bench/proof_oracle.py) specify the actual pipeline.

## Fixed DSR and startup counting

In automatic mode Tactix can emit PBP for a startup counting refutation.
If you require `--dsr`, the CLI runs the original formula again using the
same strategy settings with startup counting disabled. Other settings such
as extended resolution and XOR/ITE factoring carry over. This second
solve supplies the DSR certificate. The CLI reports UNSAT once the second
solve completes the proof. The `c follow-on` lines record its work and time.
Report total wall time across both solves when comparing with automatic mode.
An interrupted follow-on yields `s UNKNOWN`. An unexpected follow-on failure
is an error.
