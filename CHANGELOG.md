# Changelog

All notable user-visible changes are recorded here. The project follows
semantic versioning; the public C API remains source-compatible within the
0.x release line unless a change is called out explicitly.

## [Unreleased]

- **Breaking:** online programs use one `tactix_online_step`,
  `tactix_online_program` and `tactix_online_configure`, which replace the
  numbered variants; `tactix_online_executor_configure` takes no version.
- **Breaking:** rule ids, Lucky instances, parameter kinds and
  `TACTIX_CFG_*` values are numbered without gaps. Experimental switches with
  no remaining use are gone: the TransitiveReduce parameter kind, Vivify's
  `reuse` (and that argument of `tactix_set_vivify_parameters`), Factor's
  `demote_fresh` and Substitute's `demote_substituted`.
- Persistent IPASIR sessions with assumptions, owned results/certificates, and
  core extraction and minimization.
- Added opt-in backtrackable inprocessing for incremental queries, with
  subsumption, self-subsuming resolution, and bounded variable elimination.
- Experimental Python bindings and programmable strategies, including CRUX,
  Chvátal, public ER regions, and reusable strategy tools.
- `tactix-default` implements the default strategy in C and replaces `tactix-public`.
- **Breaking:** The [`default` strategy](docs/cli.md#configure-the-default-strategy)
  now rejects legacy option names and values. Switches take `0` or `1`
  (e.g. `--factor-fx=1` or `TACTIX_FACTOR_FX=1`). Conflict ER also accepts
  `auto`. Other modes use descriptive names.
- C, IPASIR and Python now use the CLI defaults for XOR/ITE factoring,
  automatic conflict ER, startup matching counts, affine quotients and
  BVE gate recognition. Startup parity defaults to arity eight. The public
  action supports widths up to sixteen on eligible inputs.
- The default strategy budgets initial [XOR/ITE factoring](docs/extended-resolution.md#factor-xor-and-if-then-else-gates)
  by ordinary factoring work and gate support. The `factor_fx_probes`
  counter records searches. Only a successful rewrite enables continued
  gate factoring.
- Programmable strategies can apply FX, ER nomination, shared definition,
  learned-pair replacement, conflict substitution, and startup proof actions
  directly through the C and Python interfaces.
- Strategies can supply the premises of startup matching, parity and
  counter-cover refutations. The new Hall, Tseitin and vertex cover example
  strategies use them on the MI, RT and TS families.
- `tactix_cdcl_run` runs DefaultPolicy's search in bounded episodes, set by its
  search-time settings, between a strategy's own root work.
- Default proofs use automatic DSR-first routing (`--auto-proof`); `--dsr` and
  `--pbp` select explicit modes.
- **Breaking:** DRAT/LRAT output is removed; `--drat`, `--lrat` and C proof-format
  values 0–2 are rejected. Witness-free DSR remains convertible to DRAT for checking.
- Reduced proof/journal overhead and fixes to RAT checking, variable elimination,
  and its composition with structured symmetry reasoning.

## [0.2.1] - 2026-10-22

### Removed

- Removed the legacy `--auto-proof` option and
  `TACTIX_PROOF_AUTOMATIC`. Proof-format value 5 remains reserved and is
  rejected. Use the default whole-run PBP route or request DSR explicitly.

### Fixed

- Public clients can select LRAT before `tactix_read_dimacs`; the deferred
  input replay is now attached when file ingestion completes.
- Explicit DSR keeps the startup-certificate boundary open for native startup
  refutations instead of disabling those proof-producing paths prematurely.

## [0.2.0] - 2026-10-20

### Changed

- Whole-run pseudo-Boolean proof (PBP) output is now the command-line default.
  The explicit `--pbp` spelling is unchanged. `--auto-proof` retains the
  former startup-PBP/binary-DSR selection, and `--dsr`, `--drat`, and `--lrat`
  remain available.
- The default PBP verification route is pinned VeriPB elaboration followed by
  independently verified CakePB checking against the original CNF.

### Added

- Public proof-producing algebraic and cardinality reasoning, including the
  whole-run PBP serialization needed to compose ordinary CDCL, RAT, RUP,
  substitution-redundancy, and exact deletion events.
- The representation-first CG collection: 23 independently checked Tier-D
  instances across 16 normalized families, with reproducible evidence and
  input-hash verification.
- Reusable full Tier-D campaign, scoring, cleanup, and all-job storage-governor
  tooling.

### Fixed

- PBP now publishes propagation-derived root units before their reasons can be
  deleted.
- The PBP `f` header counts original input constraints rather than using the
  largest interleaved internal clause identifier.
- Controller-native discovery interruption now terminates cleanly instead of
  reporting a selection error.
- Affine publication now completes an UNSAT proof when a derived unit opposes
  an existing root unit instead of aborting.

### Validation

- The final candidate passed 372/372 Debug and 372/372 Release tests, 40
  runtime-harness tests, 33 proof-oracle tests, and all three paper-relative
  performance gates within the paper-plus-10% allowance.
- Full Tier D contains 1,002 independently verified answers: 483 checked SAT
  models and 519 VeriPB+CakePB-checked UNSAT proofs. Seven inherited proof
  censors remain explicitly classified rather than treated as verification.

## [0.1.0] - 2026-10-17

- First public release with the installable solver and C strategy interface.
- Added progress output, installable CMake and pkg-config metadata, and robust
  compressed-input error reporting while preserving the paper strategy.

[0.2.1]: https://github.com/ai-ar-research/Tactix/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/ai-ar-research/Tactix/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/ai-ar-research/Tactix/releases/tag/v0.1.0
