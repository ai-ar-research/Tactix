# Apply an inprocessing rule

Bounded variable elimination, or BVE, tries to remove a variable by resolving
clauses with opposite signs of that variable. For example, eliminating
`x1` from `(x1 ∨ x2) ∧ (¬x1 ∨ x3)` leaves `(x2 ∨ x3)`. Tactix
remembers how to recover a value for `x1` when it returns a model.
The bounds help avoid replacing a few clauses with many new ones.

In these examples, `solver` holds the loaded formula at the root, and
`bve_id` is the ID of `BVE`. Try each form on a fresh session with the
same clauses. Applying BVE changes the session and can remove a variable
that a later call would have selected.

## Let the rule choose

This calls the canonical BVE round. It tries candidates from its ranking
and stops at the first change, a refutation, or the end of the candidates.

```c
int result = tactix_apply(solver, bve_id);
```

## Choose a variable yourself

Scan the choices returned by `tactix_rule_instances`, or construct a known
BVE payload using the positive DIMACS variable number. This asks BVE to try
`x1` specifically, while keeping the current limits in force.

```c
int result = tactix_apply_instance(solver, bve_id, TACTIX_LIT_INSTANCE(1));
```

A request can make no change when the variable is already fixed, eliminated,
or too costly to eliminate under the current limits. See the
[rule result codes](../c-api.md#find-and-apply-rules).

## Give an application its own settings

This online step asks for the same variable and limits the number of
non-tautological resolvents the application can generate to two. It sets no
gate recognizers and permits no increase in the number of clauses.
`budget_unlimited` leaves the program's separate work accounting unbounded.
The per-variable bounds still apply.

```c
uint64_t variable = TACTIX_LIT_INSTANCE(1);
tactix_online_step step = {
    .step_id = 1,
    .rule_id = bve_id,
    .granularity = TACTIX_ONLINE_GRANULARITY_ONE,
    .instances = &variable,
    .instance_count = 1,
    .repeat_mode = TACTIX_ONLINE_REPEAT_ONCE,
    .repeat_limit = 1,
    .work_unit = TACTIX_ONLINE_WORK_BVE_TICKS,
    .budget_unlimited = 1,
};
step.parameters.kind = TACTIX_ONLINE_PARAMETERS_BVE;
step.parameters.value.bve = (tactix_online_bve_parameters){
    .occurrence_limit = 20,
    .clause_size_limit = 10,
    .resolvent_size_limit = 10,
    .resolvent_count_limit = 2,
    .xor_arity_limit = 2,
    .definition_cores = 1,
};
tactix_online_program program = {
    .steps = &step,
    .step_count = 1,
    .repeat_mode = TACTIX_ONLINE_REPEAT_ONCE,
    .repeat_limit = 1,
};
tactix_online_result result;
if (tactix_online_configure(solver, &program, 1,
                            TACTIX_ONLINE_RECONFIGURE_RESET) != 0 ||
    tactix_online_advance(solver, &result) != 0)
    return -1;
```

For this single application, inspect `result.status` and `result.rule_result`
before choosing the next action. The first reports how the configured step
ended. The second reports the rule's own result. See the
[API result definitions](../../include/tactix.h#L1831-L1866) and
[complete online API tests](../../tests/test_online_api.c).
