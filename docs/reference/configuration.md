# Find and set configurations

Choose the setter based on what you want to control. The same rule can have
settings in more than one place. An inprocessing schedule decides **when**
to call a rule. A rule profile decides **how** that application runs.

| What you are configuring | Where to set it | Where to find the names and values |
| --- | --- | --- |
| CLI behavior such as the proof format or gate recognition for elimination | CLI flags | `build/release/tactix --help` and the [CLI option parser](../../src/main.cpp#L281) |
| The built-in strategy's startup, search mode, or inprocessing schedule | `TACTIX_*` environment settings, `tactix_set_default_option`, or `tactix_ipasir_set_default_option` | The [strategy's option reader](../../src/policies/default_policy.cpp#L2915) and the [factoring and startup options](../../src/policies/default_policy.cpp#L2868) |
| The search you call with `tactix_cdcl_run` | `tactix_cdcl_set` on the episode handle | The [episode contract](../../include/tactix.h#L388-L406), [setting names and defaults](../../src/policies/default_setting_fields.hpp), and [accepted keys](../../src/policies/default_policy.cpp#L1652) |
| A rule you apply or place in an online program | The rule's dedicated setter, `tactix_install_parameters`, or the online step's `parameters` field | [Public setter declarations](../../include/tactix.h#L256), [profile tags](../../include/tactix.h#L740), and the matching `tactix_online_*_parameters` structures in [`tactix.h`](../../include/tactix.h) |

## Configure the built-in strategy

These settings apply when you call `tactix_solve` or use the built-in IPASIR
strategy. Use `NAME=value` before a CLI command or give the same name and
value as strings to the appropriate C setter.

| Setting | Example value | Effect |
| --- | --- | --- |
| `TACTIX_FORCE_MODE` | `stable` or `focused` | Keep the built-in search in one mode |
| `TACTIX_SLOT_DISABLE` | `Backbone,Sweep` | Disable those scheduled rules |
| `TACTIX_SLOT_ENABLE` | `Vivify` | Enable that rule in the built-in schedule |
| `TACTIX_SLOT_PERMILLE` | `Vivify:200` | Set the rule's effort share in parts per thousand of its work measure |
| `TACTIX_SLOT_MAX_APPLIES` | `Vivify:2` | Cap applications in a scheduled step |
| `TACTIX_FACTOR_FX` | `0` or `1` | Disable or enable XOR/ITE factoring |
| `TACTIX_CONFLICT_ER` | `auto`, `eager`, or `off` | Choose how conflict-clause definitions are introduced |
| `TACTIX_STARTUP_MATCHING_COUNT` | `0` or `1` | Disable or enable a startup counting check |

Use comma-separated names for the enable and disable lists, or
`Rule:value` pairs for effort and application limits. Rule names are case-sensitive. Some switches are triggered by
presence. For example, leave `TACTIX_NO_BVE` unset to avoid disabling BVE.
The option reader documents how each value is interpreted. A successful
`tactix_set_default_option` stores a name beginning with `TACTIX_`. Check the
option reader to confirm that the strategy consumes that name.

The default strategy interprets the values when it runs. Depending on the
setting, an invalid value can be ignored, replaced by a default, or cause
configuration validation to fail. Use `TACTIX_STRATEGY_CONFIG=1` on a
non-quiet CLI run to print the configuration actually used. For a plain C
session, set `TACTIX_STRATEGY_CONFIG` to `"1"` with
`tactix_set_default_option` before calling `tactix_solve` to print the same
kind of record.

The getters `tactix_strategy_integer`, `tactix_strategy_real`, and
`tactix_strategy_text` read a reference configuration and its snapshot keys,
such as `mode.force`. They do not report an episode handle's settings or
all parsed `TACTIX_*` overrides. For example, use the run's printed
configuration to confirm a `TACTIX_FORCE_MODE` setting.

## Configure search episodes

Use dotted keys and string values. For example, set `restart.policy` to
`"2"` for Luby restarts and `restart.base_interval` to `"32"`. Set
`branching.random_seed` to a decimal seed, or `mode.force` to `"0"` for
alternating modes, `"1"` for focused, or `"2"` for stable. Check the return
from `tactix_cdcl_set` for an unknown key or invalid value. For geometric
restarts, `restart.growth_permille` must exceed 1000 so the interval grows.

The handle supplies the search configuration. Supported environment and
session options are applied when the episode enters or refreshes that
configuration. For example, a session's `TACTIX_FORCE_MODE=stable` can
override `mode.force` on the handle. To compare handle settings, clear
overlapping environment and session overrides. The
[episode setter implementation](../../src/api/cdcl_search.cpp) and
[configuration validation](../../src/policies/default_policy.cpp#L1031)
give the exact checks.

## Configure rules you apply yourself

The typed profiles cover rules such as BVE, Vivify, Sweep, Factor, and
conflict analysis. Find the rule's profile tag
(`TACTIX_ONLINE_PARAMETERS_*`), then read the fields and enum constants
in the header. For example, the BVE profile lets you choose gate families,
limit the clause growth or resolvent count, and restrict a generated pass
to variables that occur with only one sign. The Vivify profile selects its
clause scope and allows a bounded dose in an online step.

Use `tactix_install_parameters` to set a supported profile for later direct
calls and online steps that inherit it. Pass a profile on the step when the
settings are specific to that application. Install profiles again on a new
borrowed IPASIR execution view when your strategy requires them. See the
[profile installation contract](../../include/tactix.h#L1928-L1948)
and [BVE examples](inprocessing.md).
