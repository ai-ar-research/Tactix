# Example strategies

The customized strategies each use one C source file and call the [public C API](../include/tactix.h).
IPASIR uses the same Cruxmiter and Chvátal implementations as the example executables.
[docs/strategies.md](../docs/strategies.md) walks through writing one.

| Example | What it shows |
|---|---|
| `demo1_dpll.c`, `demo2_no_restarts.c` | DPLL and CDCL without restarts from four rules |
| `demo3_scripted_default.c` | The shared public search scheduler |
| `default_strategy/` | The complete default strategy in C (`tactix-default`) |
| `cruxmiter_policy.c` | Congruence, substitution and backbone preprocessing for multiplier miters |
| `chvatal_policy.c` | Merging duplicate totalizer counters for Chvátal subproblems |
| `php_er_policy.c` | Extension definitions before ordinary solving |
| `hall_policy.c` | Hidden pigeonholes (MI): a Hall violator refuted by counting |
| `tseitin_policy.c` | XOR encodings (RT): an inconsistent equation subset refuted by parity |
| `vertex_cover_policy.c` | Vertex-cover cardinality (TS): a clique cover refutes the counter |

The last three recognize their structure from literal roles alone, so renamed
variables, flipped signs and reordered clauses do not change the result. They
pass the recognized premises to a startup action, which validates them against
the input and writes a pseudo-Boolean refutation. Their fallback calls the
library strategy with CLI-style startup and gate settings. Each takes
`CNF [PROOF]`. The baseline in the table is the `tactix` CLI binary.

| Strategy | Family | Verified (strategy / `tactix`) |
|---|---|---|
| `tactix-hall-policy` | MI | 23 / 10 of 23 |
| `tactix-tseitin-policy` | RT | 133 / 87 of 139 |
| `tactix-vertex-cover-policy` | TS | 339 / 331 of 340 |
