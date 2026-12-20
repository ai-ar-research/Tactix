#include "policies/strategy_settings.hpp"

#include "policies/default_inprocess.hpp"
#include "policies/default_strategy_config.hpp"
#include "rules/bve/bve.hpp"
#include "rules/registry.hpp"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace tactix {

namespace {
thread_local const StrategySettings *active = nullptr;

enum class Kind { Boolean, Number, Real, Choice, Gates, RuleList, RuleMap };
struct Option {
  const char *name;
  Kind kind;
  const char *syntax;
  uint64_t minimum = 0, maximum = 0;
};

constexpr Option options[] = {
#define FLAG(Name, Field) {"TACTIX_" #Name, Kind::Boolean, "0|1"},
#define NUMBER(Name, Field, Min, Max) {"TACTIX_" #Name, Kind::Number, #Min ".." #Max, Min, Max},
#define REAL(Name, Field) {"TACTIX_" #Name, Kind::Real, "nonnegative-number"},
#define CHOICE(Name, Values, DefaultIndex) {"TACTIX_" #Name, Kind::Choice, Values},
#define SPECIAL(Name, Type, Syntax) {"TACTIX_" #Name, Kind::Type, Syntax},
#include "policies/default_options.inc"
#undef FLAG
#undef NUMBER
#undef REAL
#undef CHOICE
#undef SPECIAL
};

constexpr const char *retired[] = {
    "TACTIX_NO_BUMP_REASONS", "TACTIX_NO_BVE", "TACTIX_NO_CLOSURE_DELAY",
    "TACTIX_NO_COMPACT", "TACTIX_NO_DYNAMIC_TIERS", "TACTIX_NO_EXT_REASON_BUMP",
    "TACTIX_NO_FACTOR", "TACTIX_NO_SWEEP", "TACTIX_REPHASE_BOTH_MODES",
};

template <class Check>
bool list_valid(std::string_view text, char delimiter, Check check) {
  for (;;) {
    const auto end = text.find(delimiter);
    if (!check(text.substr(0, end))) return false;
    if (end == text.npos) return true;
    text.remove_prefix(end + 1);
  }
}

int choice_index(std::string_view text, std::string_view choices) {
  for (int index = 0; !choices.empty(); ++index) {
    const auto end = choices.find('|');
    if (text == choices.substr(0, end)) return index;
    if (end == choices.npos) break;
    choices.remove_prefix(end + 1);
  }
  return -1;
}

bool integer(std::string_view text, uint64_t min, uint64_t max) {
  uint64_t value = 0;
  const auto end = text.data() + text.size();
  const auto parsed = std::from_chars(text.data(), end, value);
  return parsed.ec == std::errc{} && parsed.ptr == end && min <= value && value <= max;
}

bool rule_name(std::string_view name) {
  return !name.empty() && tactix_rule_id(std::string(name).c_str()) >= 0;
}

constexpr std::pair<std::string_view, uint32_t> gates[] = {
    {"equiv", BVE_GATE_EQUIV}, {"andor", BVE_GATE_AND_OR}, {"ite", BVE_GATE_ITE},
    {"xor", BVE_GATE_XOR}, {"def", BVE_GATE_DEFINITION}};

bool parse_gates(std::string_view text, uint32_t &mask) {
  if (text == "all") { mask = ~0u; return true; }
  if (text == "none") { mask = 0; return true; }
  mask = 0;
  return list_valid(text, ',', [&](std::string_view item) {
    for (const auto &[name, bit] : gates)
      if (name == item) { mask |= bit; return true; }
    return false;
  });
}

std::string rule_option(std::string_view prefix, std::string_view rule) {
  std::string result(prefix);
  for (char c : rule)
    result += c >= 'a' && c <= 'z' ? char(c - 'a' + 'A') : c;
  return result;
}

// Build the per-rule names once, including for repeated IPASIR queries.
struct RuleOptions {
  std::string cursor, order;
};

const std::vector<RuleOptions> &rule_options() {
  static const auto names = [] {
    std::vector<RuleOptions> result;
    for (const auto &rule : tactix_rules())
      result.push_back({rule_option("TACTIX_CURSOR_", rule.name),
                        rule_option("TACTIX_ORDER_", rule.name)});
    return result;
  }();
  return names;
}

bool valid_value(const Option &option, const char *value) {
  if (!value) return true;
  const std::string_view text(value);
  switch (option.kind) {
  case Kind::Boolean: return text == "0" || text == "1";
  case Kind::Number: return integer(text, option.minimum, option.maximum);
  case Kind::Real: {
    char *end = nullptr;
    const double number = std::strtod(value, &end);
    return end != value && !*end && std::isfinite(number) && number >= 0;
  }
  case Kind::Choice: return choice_index(text, option.syntax) >= 0;
  case Kind::Gates: {
    uint32_t mask;
    return parse_gates(text, mask);
  }
  case Kind::RuleList: return list_valid(text, ',', rule_name);
  case Kind::RuleMap:
    return list_valid(text, ',', [&](std::string_view item) {
      const auto colon = item.find(':');
      return colon != item.npos && rule_name(item.substr(0, colon)) &&
             integer(item.substr(colon + 1), 0,
                     std::string_view(option.name) == "TACTIX_SLOT_PERMILLE" ? 1000 : UINT32_MAX);
    });
  }
  return false;
}
} // namespace

const char *strategy_setting(const char *name) {
  if (active)
    for (const auto &[key, value] : *active)
      if (key == name) return value.c_str();
  return std::getenv(name);
}

bool strategy_flag(const char *name) {
  const char *value = strategy_setting(name);
  return value && !std::strcmp(value, "1");
}

int strategy_choice(const char *name) {
  if (const char *value = strategy_setting(name))
    for (const auto &option : options)
      if (option.kind == Kind::Choice && !std::strcmp(name, option.name))
        return choice_index(value, option.syntax);
  return -1;
}

bool valid_strategy_option(std::string_view name, const char *value) {
  for (const auto &option : options)
    if (name == option.name) return valid_value(option, value);
  if (name.starts_with("TACTIX_CURSOR_") || name.starts_with("TACTIX_ORDER_")) {
    for (const auto &rule : rule_options()) {
      if (name == rule.cursor)
        return !value || std::string_view(value) == "0" || std::string_view(value) == "1";
      if (name == rule.order) {
        CandidateOrder order;
        return !value || parse_candidate_order(value, &order);
      }
    }
  }
  return false;
}

int set_strategy_option(StrategySettings &settings, const char *name, const char *value) {
  if (!name || !valid_strategy_option(name, value)) return -1;
  for (auto it = settings.begin(); it != settings.end(); ++it)
    if (it->first == name) {
      if (value) it->second = value;
      else settings.erase(it);
      return 0;
    }
  if (value) settings.emplace_back(name, value);
  return 0;
}

bool validate_strategy_options(std::string &error) {
  for (const char *name : retired)
    if (std::getenv(name)) {
      error = std::string("retired strategy option ") + name;
      return false;
    }
  const auto valid = [&](const char *name) {
    const char *value = strategy_setting(name);
    if (!value || valid_strategy_option(name, value)) return true;
    error = std::string("invalid strategy option ") + name + "=" + value;
    return false;
  };
  for (const auto &option : options)
    if (!valid(option.name)) return false;
  for (const auto &rule : rule_options())
    if (!valid(rule.cursor.c_str()) || !valid(rule.order.c_str())) return false;
  return true;
}

std::string strategy_option_name(std::string_view flag) {
  std::string name = "TACTIX_";
  for (char c : flag) {
    if (c == '-') name += '_';
    else if (c >= 'a' && c <= 'z') name += char(c - 'a' + 'A');
    else if (c >= '0' && c <= '9') name += c;
    else return {};
  }
  return name;
}

static std::string choice_value(std::string_view choices, unsigned index) {
  for (unsigned i = 0; i < index; ++i)
    choices.remove_prefix(choices.find('|') + 1);
  return std::string(choices.substr(0, choices.find('|')));
}

std::string strategy_option_help() {
  const auto config = shipped_default_strategy_config();
  const std::string defaults[] = {
#define FLAG(Name, Field) std::to_string(config.Field),
#define NUMBER(Name, Field, Min, Max) std::to_string(config.Field),
#define REAL(Name, Field) std::to_string(config.Field),
#define CHOICE(Name, Values, DefaultIndex) choice_value(Values, static_cast<unsigned>(DefaultIndex)),
#define SPECIAL(Name, Type, Syntax) Kind::Type == Kind::Boolean ? "0" : "",
#include "policies/default_options.inc"
#undef FLAG
#undef NUMBER
#undef REAL
#undef CHOICE
#undef SPECIAL
  };
  static_assert(std::size(defaults) == std::size(options));
  size_t index = 0;
  std::string result;
  for (const auto &option : options) {
    result += "  --";
    for (const char *p = option.name + 7; *p; ++p)
      result += *p == '_' ? '-' : (*p >= 'A' && *p <= 'Z' ? char(*p - 'A' + 'a') : *p);
    result += '=';
    if (option.kind == Kind::Number)
      result += std::to_string(option.minimum) + ".." + std::to_string(option.maximum);
    else result += option.syntax;
    const auto &value = defaults[index++];
    if (!value.empty()) result += "  (default " + value + ")";
    if (option.kind == Kind::Gates) result += "  (default equiv,andor,ite,def)";
    result += '\n';
  }
  result += "  --cursor-RULE=0|1\n  --order-RULE=native|reverse|random|occ-asc|occ-desc|negocc-desc|heuristic\n";
  return result;
}

uint32_t strategy_bve_gates(uint32_t fallback) {
  if (const char *value = strategy_setting("TACTIX_BVE_GATES")) {
    uint32_t mask;
    if (parse_gates(value, mask)) return mask;
  }
  return fallback;
}

ScopedStrategySettings::ScopedStrategySettings(const StrategySettings *settings)
    : previous_(active) {
  active = settings;
}

ScopedStrategySettings::~ScopedStrategySettings() { active = previous_; }

} // namespace tactix
