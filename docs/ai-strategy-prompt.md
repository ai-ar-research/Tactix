# Prompt for AI strategy design

Fill in the brackets and use the [strategy examples](strategies.md) as
starting points.

```text
Design and implement a Tactix strategy for [benchmark family and known
structure]. Compare it with [baselines] against [performance target].
Use the public C API and respect each rule's state requirements.
Use counters to confirm which actions ran and what they changed.

Make a deterministic 50/25/25 train/validation/test split within each family.
Develop on training data, use validation to select among a small set of
predeclared candidates, and evaluate the frozen winner once on the test set.
For family-specific selection, use metadata available at deployment and keep
a reliable fallback. Test strategy transitions and fallback paths.

Check every SAT model and UNSAT proof with independent checkers. Match inputs,
hardware and limits across solvers. Pin revisions, build flags, settings,
seeds and input hashes. Use ablations to test each proposed improvement.

Deliver the strategy, a short explanation and reproducible commands. Report
solved counts, timeouts, PAR-2, per-instance times and speedups on jointly
solved instances for each split. Label timings as solve-only, complete
certificate-producing runs, or independent checking. Include the proof route
and the cost of any follow-on solve in your certificate-producing results.
```
