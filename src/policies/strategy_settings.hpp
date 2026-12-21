// Named settings of the default strategy.
//
// The default strategy reads its optional settings by name (TACTIX_*). A C
// interface session can set them explicitly (tactix_set_default_option);
// while that session solves, its settings take precedence over the process
// environment, which remains the fallback for the command line.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tactix {

using StrategySettings = std::vector<std::pair<std::string, std::string>>;

// Indexed by the public rule id.
struct RuleOptions {
  std::string cursor, order;
};
const std::vector<RuleOptions> &strategy_rule_options();

// The session's value for `name` if one is in scope, else the environment's.
const char *strategy_setting(const char *name);
bool strategy_flag(const char *name);
// Index of a supplied choice in the catalog, or -1 if absent.
int strategy_choice(const char *name);
bool valid_strategy_option(std::string_view name, const char *value);
int set_strategy_option(StrategySettings &, const char *name, const char *value);
// Validate effective environment/session options before beginning a solve.
bool validate_strategy_options(std::string &error);
std::string strategy_option_name(std::string_view cli_flag);
std::string strategy_option_help();
uint32_t strategy_bve_gates(uint32_t fallback);

// Makes `settings` visible to strategy_setting on this thread for the scope.
class ScopedStrategySettings {
public:
  explicit ScopedStrategySettings(const StrategySettings *settings);
  ~ScopedStrategySettings();
  ScopedStrategySettings(const ScopedStrategySettings &) = delete;
  ScopedStrategySettings &operator=(const ScopedStrategySettings &) = delete;

private:
  const StrategySettings *previous_;
};

} // namespace tactix
