// The C default strategy (examples/default_strategy) against DefaultPolicy
// (plan §5.6 acceptance, §8.4 correspondence gate): on every correspondence
// fixture both solve a fresh C session under the same configuration and must
// agree on verdict, model, certificate bytes and trajectory counters. A
// fixture that reaches an unported C schedule path fails the comparison.
#include "unit_test.hpp"
#include "default_correspondence.hpp"

#define tactix tactix_c_handle
#include "tactix_default.h"
#include "tactix_schedule.h"
#include "forecast.h"
#undef tactix

#include <chrono>
#include <cstdlib>
#include <iostream>

using namespace correspondence;

namespace {

// A fixed LCG, so every build sees the same formulas.
struct Lcg {
  uint64_t state;
  uint32_t operator()() {
    state = state * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<uint32_t>(state >> 33);
  }
};

// Tseitin AND/OR/XOR gate definitions over fresh variables above `next`.
struct Gates {
  std::vector<std::vector<int>> out;
  int next;
  int gate_and(int a, int b) {
    const int g = ++next;
    out.push_back({-g, a});
    out.push_back({-g, b});
    out.push_back({g, -a, -b});
    return g;
  }
  int gate_or(int a, int b) { return -gate_and(-a, -b); }
  int gate_xor(int a, int b) {
    const int g = ++next;
    out.push_back({-g, a, b});
    out.push_back({-g, -a, -b});
    out.push_back({g, -a, b});
    out.push_back({g, a, -b});
    return g;
  }
};

// A random 3-CNF near the satisfiability threshold.
std::vector<std::vector<int>> random_3cnf(int variables, int clauses, uint64_t seed) {
  std::vector<std::vector<int>> out;
  Lcg next{seed};
  for (int c = 0; c < clauses; ++c) {
    std::vector<int> clause;
    while (clause.size() < 3) {
      const int v = static_cast<int>(next() % variables) + 1;
      bool repeated = false;
      for (int l : clause) repeated |= l == v || l == -v;
      if (!repeated) clause.push_back(next() & 1 ? v : -v);
    }
    out.push_back(clause);
  }
  return out;
}

// A gate-level miter of two ripple-carry adders: XOR/majority gates against an
// AND/OR decomposition of the same sums and carries, their outputs XOR-ed and
// disjoined (UNSAT). Gate definitions, equivalences and shared structure.
std::vector<std::vector<int>> adder_miter(int bits) {
  Gates g{{}, 2 * bits};
  const auto gate_and = [&](int a, int b) { return g.gate_and(a, b); };
  const auto gate_or = [&](int a, int b) { return g.gate_or(a, b); };
  const auto gate_xor = [&](int a, int b) { return g.gate_xor(a, b); };
  std::vector<int> first, second;
  int carry1 = 0, carry2 = 0;
  for (int i = 0; i < bits; ++i) {
    const int a = i + 1, b = bits + i + 1;
    // Encoding one: sum = a ^ b ^ c, carry = majority via XOR gates.
    const int half = gate_xor(a, b);
    first.push_back(carry1 ? gate_xor(half, carry1) : half);
    carry1 = carry1 ? gate_or(gate_and(a, b), gate_and(half, carry1)) : gate_and(a, b);
    // Encoding two: the same functions through AND/OR of literals.
    const int both = gate_and(a, b), neither = gate_and(-a, -b);
    const int differ = -gate_or(both, neither);
    second.push_back(carry2 ? gate_or(gate_and(differ, -carry2), gate_and(-differ, carry2))
                            : differ);
    carry2 = carry2 ? gate_or(both, gate_and(differ, carry2)) : both;
  }
  first.push_back(carry1);
  second.push_back(carry2);
  std::vector<int> any;
  for (size_t i = 0; i < first.size(); ++i) any.push_back(gate_xor(first[i], second[i]));
  g.out.push_back(any);
  return g.out;
}

// A commutativity miter of two array multipliers, a*b against b*a (UNSAT):
// partial-product AND gates and full-adder rows that survive preprocessing.
std::vector<std::vector<int>> multiplier_miter(int bits) {
  Gates g{{}, 2 * bits};
  const auto gate_and = [&](int a, int b) { return g.gate_and(a, b); };
  const auto gate_or = [&](int a, int b) { return g.gate_or(a, b); };
  const auto gate_xor = [&](int a, int b) { return g.gate_xor(a, b); };
  const auto multiply = [&](const std::vector<int> &x, const std::vector<int> &y) {
    std::vector<int> row(2 * bits, 0);
    for (int i = 0; i < bits; ++i) {
      int carry = 0;
      for (int j = 0; j < bits; ++j) {
        const int product = gate_and(x[j], y[i]);
        const int current = row[i + j];
        if (!current && !carry) {
          row[i + j] = product;
          continue;
        }
        const int addend = current ? current : carry;
        const int third = current && carry ? carry : 0;
        const int half = gate_xor(product, addend);
        const int half_carry = gate_and(product, addend);
        if (third) {
          row[i + j] = gate_xor(half, third);
          carry = gate_or(half_carry, gate_and(half, third));
        } else {
          row[i + j] = half;
          carry = half_carry;
        }
      }
      row[i + bits] = carry;
    }
    return row;
  };
  std::vector<int> a, b;
  for (int i = 0; i < bits; ++i) a.push_back(i + 1), b.push_back(bits + i + 1);
  const std::vector<int> first = multiply(a, b), second = multiply(b, a);
  std::vector<int> any;
  for (size_t i = 0; i < first.size(); ++i)
    if (first[i] && second[i]) any.push_back(gate_xor(first[i], second[i]));
  g.out.push_back(any);
  return g.out;
}

// A Tseitin parity system on a random 3-regular multigraph (edge variables,
// vertex charges with odd total: UNSAT), or with even total (SAT).
std::vector<std::vector<int>> tseitin_3regular(int vertices, bool odd, uint64_t seed) {
  std::vector<int> stubs;
  for (int v = 0; v < vertices; ++v)
    for (int k = 0; k < 3; ++k) stubs.push_back(v);
  Lcg next{seed};
  for (size_t i = stubs.size(); i > 1; --i)
    std::swap(stubs[i - 1], stubs[next() % i]);
  std::vector<std::vector<int32_t>> incident(vertices);
  for (size_t i = 0; i + 1 < stubs.size(); i += 2) {
    const int32_t edge = static_cast<int32_t>(i / 2 + 1);
    incident[stubs[i]].push_back(edge);
    incident[stubs[i + 1]].push_back(edge);
  }
  std::vector<std::pair<std::vector<int32_t>, bool>> rows;
  for (int v = 0; v < vertices; ++v) rows.push_back({incident[v], odd && v == 0});
  return xors(rows);
}

// A random 3-CNF with parity chains over its variables (XOR structure the
// persistent affine search recognizes beside clausal search).
std::vector<std::vector<int>> parity_3cnf(int variables, int clauses, int chains, uint64_t seed) {
  std::vector<std::vector<int>> out = random_3cnf(variables, clauses, seed);
  Lcg next{seed ^ 0x5bd1e995u};
  std::vector<std::pair<std::vector<int32_t>, bool>> rows;
  for (int c = 0; c < chains; ++c) {
    std::vector<int32_t> row;
    while (row.size() < 3) {
      const int32_t v = static_cast<int32_t>(next() % variables) + 1;
      if (std::find(row.begin(), row.end(), v) == row.end()) row.push_back(v);
    }
    rows.push_back({row, (next() & 1) != 0});
  }
  for (auto &clause : xors(rows)) out.push_back(clause);
  return out;
}

// A random 3-CNF with planted equivalence chains over its variables.
std::vector<std::vector<int>> equivalences_3cnf(int variables, int clauses, int chains,
                                               uint64_t seed) {
  std::vector<std::vector<int>> out = random_3cnf(variables, clauses, seed);
  Lcg next{seed * 0x9e3779b97f4a7c15ull + 1};
  for (int c = 0; c < chains; ++c) {
    const int a = static_cast<int>(next() % variables) + 1;
    const int b = static_cast<int>(next() % variables) + 1;
    if (a == b) continue;
    const int lb = next() & 1 ? b : -b;
    out.push_back({-a, lb});
    out.push_back({a, -lb});
  }
  return out;
}

// The shipped structured-root stages, which the command line runs.
void shipped_stages(DefaultStrategyConfig &c, Kernel &) {
  c.inprocess.structured_root_stages =
      DefaultStrategyConfig::structured_root_preprocessing_stages();
  c.inprocess.structured_root_bounded_backtracking_stages =
      DefaultStrategyConfig::bounded_backtracking_structured_root_preprocessing_stages();
}

// Keep the input intact through preprocessing so search must exercise
// the requested action in both ports.
void search_fixture(DefaultStrategyConfig &c) {
  without_startup_models(c);
  c.affine_root_closure.enabled = false;
  c.inprocess.program.clear();
  c.inprocess.append_unlisted_rules = false;
  c.inprocess.structured_root_large_domain_stages.clear();
  c.inprocess.initial_fast_elimination = false;
  c.rephase.walk_warmup = c.rephase.late_lucky = false;
}

Fixture early_walk() {
  Fixture f;
  f.name = "early-walk";
  constexpr int n = 500;
  for (int i = 0; i < n; ++i)
    for (int s : {1, -1})
      f.dimacs.push_back({s * (i + 5), s * (5 + (i + 1) % n), s * (5 + (i + 2) % n)});
  // A uniform lucky sweep fails in either order. The first two signs at
  // each end must differ, but only the next assignment reveals this.
  for (int s : {1, -1})
    for (int t : {s, -s}) {
      f.dimacs.push_back({s, 3 * s, 4 * t});
      f.dimacs.push_back({2 * s, -3 * s, 4 * t});
      f.dimacs.push_back({(n + 8) * s, (n + 6) * s, (n + 5) * t});
      f.dimacs.push_back({(n + 7) * s, -(n + 6) * s, (n + 5) * t});
    }
  f.configure = [](DefaultStrategyConfig &c, Kernel &) {
    search_fixture(c);
    c.graph_labeling_model.enabled = false;
  };
  return f;
}

// Routine coverage includes the shared, FX and small public-session fixtures.
// Extended coverage adds larger generated, profile, structured and session fixtures.
std::vector<Fixture> all_fixtures(bool extended) {
  std::vector<Fixture> out = correspondence::fixtures();
  out.push_back(early_walk());
  Fixture two;
  two.dimacs = xors({{{1, 3, 4}, false}, {{2, 3, 4, 5}, false}});
  delayed_gates(two, 5);
  // Exercise pending reasons through search, model acceptance and analysis.
  using Mode = DefaultStrategyConfig::AffineSearch::ReasonMode;
  for (const Fixture &base : {two, mixed_affine(4), mixed_affine(6)})
    for (const auto mode : {Mode::EagerSourceSupport, Mode::Deferred, Mode::DetachedMinimal,
                            Mode::DetachedSource, Mode::LazySource, Mode::LazyMinimal}) {
      Fixture f = base;
      f.name = "affine-reasons-" + std::to_string(max_variable(f)) + "-" +
               std::to_string(static_cast<int>(mode));
      f.configure = [mode](DefaultStrategyConfig &c, Kernel &) {
        search_fixture(c);
        c.affine_search.reason_mode = mode;
        c.mode.force = 1;
        c.branching.focused_phase_switch_span = 1;
        c.branching.focused_phase_pattern = {-1};
      };
      out.push_back(std::move(f));
    }
  Fixture fx;
  fx.name = "default-fx";
  fx.dimacs = pigeonhole_dimacs(6, 5);
  fx.configure = [](DefaultStrategyConfig &c, Kernel &) {
    without_startup_models(c);
    c.startup_count.enabled = false;
    c.inprocess.factor_parameters.fx = true;
    c.inprocess.initial_fast_elimination = false;
    c.inprocess.bve_enabled = false;
    c.inprocess.couple_factor_bound = false;
    c.inprocess.eliminate_interval = c.inprocess.probe_interval = 1;
    c.inprocess.append_unlisted_rules = false;
    std::erase_if(c.inprocess.program, [](const auto &step) { return step.rule != "Factor"; });
  };
  for (bool both_signs : {false, true}) {
    Fixture first = fx;
    first.name = both_signs ? "first-fx-accept" : "first-fx-decline";
    // Enter the first eligible dose after ordinary Factor and a conflict.
    first.tune = [](Kernel &k) { k.stats.conflicts = k.stats.factor_ticks = 1; };
    // Distinct two-literal remainders survive ordinary Factor. Flipping
    // one operand on alternate pairs supports both signs of the output.
    for (int r = 33; r < 45; ++r) {
      const int right = both_signs && r % 2 ? 32 : -32;
      first.dimacs.push_back({31, right, r, r + 12});
      first.dimacs.push_back({-31, -right, r, r + 12});
    }
    out.push_back(std::move(first));
  }
  // Exercise the schedule after a previous FX publication enabled it.
  for (int remainder = 33; remainder < 45; ++remainder) {
    fx.dimacs.push_back({31, -32, remainder});
    fx.dimacs.push_back({-31, 32, remainder});
  }
  fx.tune = [](Kernel &k) { k.stats.factor_fx_publications = 1; };
  out.push_back(std::move(fx));
  Fixture matching;
  matching.name = "startup-matching";
  matching.clausal_proof = false;
  matching.dimacs = pigeonhole_dimacs(3, 2);
  matching.configure = [](DefaultStrategyConfig &c, Kernel &) {
    without_startup_models(c);
    c.startup_count.matching = true;
  };
  out.push_back(std::move(matching));
  for (bool sat : {false, true}) {
    Fixture quotient;
    quotient.name = sat ? "startup-quotient-sat" : "startup-quotient-unsat";
    quotient.clausal_proof = false;
    quotient.dimacs = xors({{{1, 2, 3, 4}, false}, {{1, 2, 4, 5}, true}, {{3, 5}, sat}});
    quotient.configure = [](DefaultStrategyConfig &c, Kernel &) {
      without_startup_models(c);
      c.startup_count.affine_quotient = true;
      c.parity_model.parameters.refutation_maximum_arity = 2;
      c.affine_model.parameters.minimum_equations = 1;
    };
    out.push_back(std::move(quotient));
  }
  if (extended) {
    const auto add = [&](std::string name, std::vector<std::vector<int>> dimacs) {
      for (unsigned profile = 1; profile <= 5; ++profile) {
        Fixture fixture;
        fixture.name = name + "-profile-" + std::to_string(profile);
        fixture.dimacs = dimacs;
        fixture.configure = [=](DefaultStrategyConfig &c, Kernel &) {
          signature_profile(c, profile);
        };
        out.push_back(std::move(fixture));
      }
    };
    add("pigeons-8-7", pigeonhole_dimacs(8, 7));
    for (uint64_t seed : {1u, 2u, 3u})
      add("random-3cnf-150-" + std::to_string(seed), random_3cnf(150, 640, seed));
    // The full default inprocessing program without startup fast elimination,
    // then the default and shipped configurations.
    const auto add_program = [&](std::string name, std::vector<std::vector<int>> dimacs) {
      Fixture fixture;
      fixture.name = name + "-program";
      fixture.dimacs = dimacs;
      fixture.configure = [](DefaultStrategyConfig &c, Kernel &) {
        c.inprocess.initial_fast_elimination = false;
      };
      out.push_back(fixture);
      fixture.name = name + "-default";
      fixture.configure = nullptr;
      out.push_back(fixture);
      fixture.name = name + "-shipped";
      fixture.configure = shipped_stages;
      out.push_back(std::move(fixture));
    };
    add_program("pigeons-6-5", pigeonhole_dimacs(6, 5));
    add_program("pigeons-8-7", pigeonhole_dimacs(8, 7));
    for (uint64_t seed : {1u, 2u, 3u, 4u})
      add_program("random-3cnf-150-" + std::to_string(seed), random_3cnf(150, 640, seed));
    add_program("random-3cnf-300-1", random_3cnf(300, 1280, 1));
    for (const char *name : {"online-config-3.cnf", "online-config-4.cnf",
                             "sweep_interrupted_direction.cnf", "sweep-retarget.cnf",
                             "pbp-substitute-terminal.cnf"})
      add_program(name, file_dimacs(fixtures_dir() + name));
    for (int bits : {4, 8, 12}) add_program("adder-miter-" + std::to_string(bits), adder_miter(bits));
    for (int bits : {4, 5, 6})
      add_program("multiplier-miter-" + std::to_string(bits), multiplier_miter(bits));
    for (uint64_t seed : {1u, 2u})
      add_program("equivalences-3cnf-" + std::to_string(seed),
                  equivalences_3cnf(200, 820, 60, seed));
    for (const char *name : {"pigeonhole-9-8.cnf", "random3sat-sat.cnf", "tseitin-40.cnf"})
      add_program(name, file_dimacs(std::string(TACTIX_EXAMPLE_CNF_DIR) + name));
    // XOR structure under the shipped configuration with structural provenance
    // bound (an "affine-" fixture), as the command line binds it: the
    // persistent affine search admits its matrix.
    const auto add_affine = [&](std::string name, std::vector<std::vector<int>> dimacs) {
      Fixture fixture;
      fixture.name = "affine-" + name;
      fixture.dimacs = std::move(dimacs);
      fixture.configure = shipped_stages;
      out.push_back(fixture);
      fixture.name += "-no-root-closure";
      fixture.configure = [](DefaultStrategyConfig &c, Kernel &) {
        c.affine_root_closure.enabled = false;
      };
      out.push_back(std::move(fixture));
    };
    for (uint64_t seed : {1u, 2u}) {
      add_affine("tseitin-3regular-odd-" + std::to_string(seed), tseitin_3regular(24, true, seed));
      add_affine("tseitin-3regular-even-" + std::to_string(seed), tseitin_3regular(24, false, seed));
    }
    for (uint64_t seed : {1u, 2u, 3u})
      add_affine("parity-3cnf-" + std::to_string(seed), parity_3cnf(120, 470, 40, seed));
    add_affine("multiplier-miter-5", multiplier_miter(5));
  }
  // Public session setup: retention advice through startup elimination, ER
  // definitions (their outputs are retained), and queued region queries run
  // before preprocessing.
  const auto add_session = [&](std::string name, std::vector<std::vector<int>> dimacs,
                               std::function<void(tactix_c_handle *)> session) {
    Fixture fixture;
    fixture.name = "session-" + name;
    fixture.dimacs = std::move(dimacs);
    fixture.session = std::move(session);
    out.push_back(std::move(fixture));
  };
  const auto retain = [](int from, int to, int step) {
    return [=](tactix_c_handle *s) {
      for (int v = from; v <= to; v += step) assert(tactix_set_variable_retention(s, v, 1) == 0);
    };
  };
  add_session("retention-adder", adder_miter(extended ? 10 : 4),
              retain(1, extended ? 60 : 24, 3));
  if (extended) {
    add_session("retention-multiplier", multiplier_miter(5), retain(1, 40, 2));
    add_session("retention-3cnf", random_3cnf(120, 500, 7), retain(1, 120, 5));
  }
  const auto extend = [](tactix_c_handle *s) {
    assert(tactix_apply(s, tactix_rule_id("Propagate")) != 20);
    int previous = 1;
    for (int v = 2; v <= 12; ++v) {
      const int gate = v % 3 == 0 ? TACTIX_EXTENSION_XOR : v % 3 == 1 ? TACTIX_EXTENSION_AND
                                                                       : TACTIX_EXTENSION_OR;
      const int output = tactix_define_extension(s, gate, previous, v % 2 ? v : -v);
      assert(output > 0);
      previous = output;
    }
  };
  if (extended) add_session("extension-3cnf", random_3cnf(100, 420, 11), extend);
  add_session("extension-adder", adder_miter(8), extend);
  const auto regions = [](bool interrupted) {
    return [=](tactix_c_handle *s) {
      assert(tactix_regions_begin(s) == 0);
      std::vector<int> first, second;
      for (int v = 1; v <= 30; ++v) first.push_back(v);
      for (int v = 20; v <= 60; ++v) second.push_back(v);
      const int a = tactix_region_add(s, first.data(), static_cast<int>(first.size()));
      const int b = tactix_region_add(s, second.data(), static_cast<int>(second.size()));
      assert(a >= 0 && b >= 0);
      const int probe = tactix_rule_id("Probe"), sweep = tactix_rule_id("Sweep");
      for (int v = 1; v <= 8; ++v) assert(tactix_region_queue(s, probe, v % 2 ? v : -v, a, 0) == 0);
      for (int v = 21; v <= 26; ++v)
        assert(tactix_region_queue(s, sweep, v % 2 ? -v : v, b, interrupted ? 1 : 2000) == 0);
    };
  };
  std::vector<std::vector<int>> failed = random_3cnf(80, 270, 5);
  for (int v = 1; v <= 7; v += 2) failed.insert(failed.end(), {{-v, v + 1}, {-v, -(v + 1)}});
  // A program listing only some rules: the registry appends the rest under
  // the reference program's phases.
  const auto add_unlisted = [&](std::string name, std::vector<std::vector<int>> dimacs) {
    Fixture fixture;
    fixture.name = std::move(name);
    fixture.dimacs = std::move(dimacs);
    fixture.configure = [](DefaultStrategyConfig &c, Kernel &) {
      std::vector<strategy::InprocessStep> kept;
      for (const auto &step : c.inprocess.program)
        if (step.rule != "Vivify" && step.rule != "TransitiveReduce" && step.rule != "Backbone")
          kept.push_back(step);
      c.inprocess.program = kept;
    };
    out.push_back(std::move(fixture));
  };
  if (extended) add_unlisted("unlisted-random-3cnf-150-1", random_3cnf(150, 640, 1));
  add_unlisted("unlisted-adder-miter-8", adder_miter(8));
  add_session("regions-3cnf", failed, regions(false));
  add_session("regions-tight-sweep", failed, regions(true));
  if (!extended)
    std::erase_if(out, [](const Fixture &fixture) {
      return fixture.name.starts_with("profile-") || fixture.name == "sweep-retarget.cnf" ||
             fixture.name.starts_with("session-regions-");
    });
  // Every fixture again under the command line's deferred startup lifetime.
  const size_t eager = out.size();
  for (size_t i = 0; i < eager; ++i) {
    Fixture fixture = out[i];
    fixture.name += "-deferred";
    fixture.deferred = true;
    out.push_back(std::move(fixture));
  }
  return out;
}

// DefaultPolicy as tactix_solve runs it, with the session's region program.
int solve_policy(tactix_c_handle *s, const DefaultStrategyConfig &config) {
  DefaultPolicy policy(config);
  return policy.solve(api_detail::kernel_for_fixed_testing(s), nullptr, api_detail::regions(s));
}

std::string unported;

int solve_c(tactix_c_handle *s, const DefaultStrategyConfig &config) {
  api_detail::strategy_configuration(s) = default_policy_configuration(config);
  const int verdict = tactix_default_solve(s, nullptr);
  const char *path = tactix_default_unported();
  unported = path ? path : "";
  return verdict;
}

Solver planned_solver(bool client, tactix_planner planner) {
  return [=](tactix_c_handle *s, const DefaultStrategyConfig &c) {
    if (client) {
      api_detail::strategy_configuration(s) = default_policy_configuration(c);
      return tactix_default_solve_planned(s, nullptr, &planner);
    }
    DefaultPolicy policy(c);
    policy.set_planner(&planner, s);
    return policy.solve(api_detail::kernel_for_fixed_testing(s), nullptr, api_detail::regions(s));
  };
}

std::string planned(const Fixture &f, const std::string &scratch, bool client, const tactix_planner &planner) {
  return emit(f, scratch, planned_solver(client, planner));
}

// A preview must neither enable disabled FX nor bypass a declined invitation.
void check_fx_plan(const Fixture &f, const std::string &scratch) {
  enum Choice { Admit, Disabled, Defer, RankFactor };
  for (Choice choice : {Admit, Disabled, Defer, RankFactor}) {
    const tactix_planner planner{&choice, [](void *data, const tactix_observation *, tactix_plan *p) {
      if (!p) return 1;
      const auto pick = *static_cast<Choice *>(data);
      p->factor_preview = 1;
      if (pick == Defer) p->arm[TACTIX_SCHED_FX].effort = -1;
      if (pick == RankFactor) p->arm[TACTIX_SCHED_FACTOR].priority = 1;
      return 1;
    }, nullptr, 0, TACTIX_VIEW_FULL};
    const auto run = [&](bool client) {
      return emit(f, scratch, [&](tactix_c_handle *s, DefaultStrategyConfig c) {
        c.inprocess.factor_parameters.fx = choice != Disabled;
        const int verdict = planned_solver(client, planner)(s, c);
        const auto &stats = api_detail::kernel_for_fixed_testing(s).stats;
        assert(verdict == 20 && stats.factor_fx_probes == (choice == Admit));
        assert(stats.factor_fx_publications == (choice == Admit));
        return verdict;
      });
    };
    const auto native = run(false);
    assert(run(true) == native);
  }
}

void check_forecasts() {
  forecasts state{};
  tactix_plan plan{};
  plan.arm[TACTIX_SCHED_PROBE].effort = 750;
  tactix_schedule s{};
  tactix_observation o{};
  o.history = &s;
  auto &a = s.accounts[TACTIX_SCHED_PROBE];
  auto &r = s.rules[0];
  auto &phase = state.arms[TACTIX_SCHED_PROBE].model;
  auto &rule = state.rules[0].model;
  auto review = [&] {
    o.search.ticks += 100;
    assert(forecast_review(&state, &o, &plan));
    assert(plan.arm[TACTIX_SCHED_PROBE].effort == 750);
    ++s.reviews;
  };
  review();
  a.calls = r.runs = 1;
  a.cost = r.work = 500;
  review(); // Startup.
  a.cost += 7; ++a.publications;
  review(); // Unattributed activity must not leak into a later sample.
  ++a.calls; a.cost += 40;
  ++r.runs; r.work += 10; ++r.effects;
  review();
  assert(phase.samples == 1 && phase.work == 40 && forecast_probability(&phase) == .25);
  assert(rule.samples == 1 && rule.work == 10 && forecast_probability(&rule) == .75);
  a.calls += 2; a.cost += 99;
  r.runs += 2; r.work += 19;
  review(); // Ambiguous batch.
  ++a.calls; ++r.runs;
  review(); // Unpaid.
  ++a.calls; a.cost += 70; ++a.publications;
  ++r.runs; r.work += 4;
  review();
  assert(phase.samples == 2 && phase.work == 110 && phase.hits == 1);
  assert(phase.squared_error == .5625 && phase.absolute_error == 30);
  assert(rule.samples == 2 && rule.work == 14 && rule.hits == 1);
  assert(state.rules[0].batches == 1 && state.rules[0].batched_calls == 2 && state.rules[0].unpaid == 1);
  assert(!state.search[0].samples);
  ++o.roots;
  review();
  ++o.search.switches;
  o.search.stable = 1;
  review();
  review();
  assert(state.search[0].samples == 1 && state.search[0].hits == 1);
  assert(state.search[1].samples == 1 && !state.search[1].hits);
  assert(forecast_review(&state, &o, nullptr) && state.reviews == s.reviews);
  s = {};
  review();
  assert(state.reviews == 1 && !phase.samples && !rule.samples && !state.search[0].samples);
}

// A different strategy drives the same executor. Exercise real full and
// partial restarts, including a change of all three search axes in place.
void check_planner(const std::string &scratch) {
  Fixture f;
  f.name = "planned-search";
  f.dimacs = pigeonhole_dimacs(7, 6);
  f.configure = [](DefaultStrategyConfig &c, Kernel &) {
    search_fixture(c);
    c.startup_count.enabled = false;
    c.restart.initial_interval = c.restart.reluctant_period = 8;
    c.restart.glue_margin = 0.5;
  };
  const auto baseline = emit(f, scratch, solve_policy);
  for (bool client : {false, true}) {
    FILE *log;
    auto *s = open_session(f, nullptr, &log);
    const tactix_planner invalid{nullptr, [](void *, const tactix_observation *, tactix_plan *) -> int {
      std::abort();
    }, nullptr, 0, UINT32_MAX};
    assert(!(client ? tactix_default_solve_planned(s, nullptr, &invalid) : tactix_solve_planned(s, &invalid)));
    const auto full = tactix_schedule_observe(s);
    assert(full.view == TACTIX_VIEW_FULL && full.variables && full.clauses && full.applicable);
    close_session(s, log);

    struct Reader {
      forecasts state{};
      uint32_t view = 0;
      bool finished = false;
    };
    const auto watch = [](void *data, const tactix_observation *o, tactix_plan *p) {
      auto &r = *static_cast<Reader *>(data);
      assert(o->view == r.view && o->history);
      if (r.view == TACTIX_VIEW_PROGRESS)
        assert(!o->clauses && !o->applicable && !o->lucky);
      else if (!o->history->reviews)
        assert(o->clauses && o->applicable);
      if (p) p->review_ticks = 1;
      else r.finished = true;
      return forecast_review(&r.state, o, p);
    };
    uint64_t reviews = 0, samples = 0;
    for (uint32_t view : {TACTIX_VIEW_FULL, TACTIX_VIEW_PROGRESS}) {
      Reader reader{{}, view};
      const tactix_planner watcher{&reader, watch, nullptr, 0, view};
      assert(planned(f, scratch, client, watcher) == baseline);
      const auto count = reader.state.search[0].samples + reader.state.search[1].samples;
      assert(reader.finished && reader.state.reviews >= 3 && count);
      if (view == TACTIX_VIEW_PROGRESS)
        assert(reader.state.reviews == reviews && count == samples);
      reviews = reader.state.reviews;
      samples = count;
    }
  }
  // Stop from inside a review after real search. Neither client may
  // install the replacement configuration or enter the next episode.
  for (bool owner : {false, true}) for (bool client : {false, true}) {
    struct Request {
      volatile sig_atomic_t stop = 0;
      int completed = 0;
      uint64_t conflicts = 0;
    } request;
    const tactix_planner planner{&request, [](void *data, const tactix_observation *o, tactix_plan *p) {
      auto &r = *static_cast<Request *>(data);
      if (!p) {
        assert(r.stop && !o->verdict && r.conflicts == o->search.conflicts);
        assert(o->history->installed.branch == TACTIX_BRANCH_NATIVE);
        ++r.completed;
      } else if (o->history->full_restarts) {
        assert(!r.stop && !o->search.level && o->search.conflicts);
        p->search.branch = TACTIX_BRANCH_EVSIDS;
        r.conflicts = o->search.conflicts;
        r.stop = 1;
      } else p->review_ticks = 1;
      return 1;
    }, nullptr, 0, TACTIX_VIEW_FULL};
    FILE *log;
    auto *s = open_session(f, nullptr, &log);
    auto &k = api_detail::kernel_for_fixed_testing(s);
    const auto c = configuration(f, k);
    if (owner) k.stop = &request.stop;
    auto *flag = owner ? nullptr : &request.stop;
    if (client) {
      api_detail::strategy_configuration(s) = default_policy_configuration(c);
      assert(!tactix_default_solve_planned(s, flag, &planner));
    } else {
      DefaultPolicy policy(c);
      policy.set_planner(&planner, s);
      assert(!tactix_set_interrupt(s, flag));
      assert(!policy.solve(k, nullptr, api_detail::regions(s)));
    }
    assert(request.completed == 1 && !k.level);
    if (owner) k.stop = nullptr;
    close_session(s, log);
  }
  struct Driver {
    bool crossed;
    uint8_t stable_phase, focused_phase;
    uint64_t reviews = 0, full = 0;
    bool stable = false, returned = false, done = false;
    bool change() const { return stable_phase || focused_phase; }
    static int choose(void *v, const tactix_observation *o, tactix_plan *p) {
      auto &d = *static_cast<Driver *>(v);
      const auto &s = *o->history;
      assert(s.reviews == d.reviews);
      if (!p) {
        d.done = true;
        assert(o->verdict == 20 && s.partial_restarts && s.full_restarts);
        assert(d.reviews == s.full_restarts + 1);
      } else {
        assert(!o->search.level && (!d.reviews || s.full_restarts > d.full));
        d.full = s.full_restarts;
        ++d.reviews;
      }
      if (s.installed.branch == TACTIX_BRANCH_EVSIDS) {
        assert(o->search.stable && s.installed.phase == d.stable_phase);
        assert(s.installed.restart == (d.crossed ? TACTIX_RESTART_GLUE : TACTIX_RESTART_RELUCTANT));
        d.stable = true;
      }
      if (d.stable && s.installed.branch == TACTIX_BRANCH_VMTF) {
        assert(!o->search.stable && s.installed.phase == d.focused_phase);
        assert(s.installed.restart == (d.crossed ? TACTIX_RESTART_RELUCTANT : TACTIX_RESTART_GLUE));
        d.returned = true;
      }
      if (!p) return 1;
      p->review_ticks = 1;
      if (d.change() && d.reviews == 2)
        p->search = {TACTIX_BRANCH_EVSIDS,
          uint8_t(d.crossed ? TACTIX_RESTART_GLUE : TACTIX_RESTART_RELUCTANT), d.stable_phase};
      if (d.change() && d.reviews == 3)
        p->search = {TACTIX_BRANCH_VMTF,
          uint8_t(d.crossed ? TACTIX_RESTART_RELUCTANT : TACTIX_RESTART_GLUE), d.focused_phase};
      return 1;
    }
  };
  const auto run = [&](bool client, bool crossed, uint8_t stable, uint8_t focused) {
    Driver driver{crossed, stable, focused};
    const tactix_planner planner{&driver, Driver::choose, nullptr, 0, TACTIX_VIEW_FULL};
    auto result = planned(f, scratch, client, planner);
    assert(driver.done && driver.reviews >= 2);
    if (driver.change()) {
      assert(driver.stable && driver.returned == (driver.reviews >= 3));
      if (focused) assert(driver.returned);
    }
    return result;
  };
  assert(run(false, false, 0, 0) == baseline && run(true, false, 0, 0) == baseline);
  // The first choice can leave a reusable prefix at *every* subsequent
  // restart. Test each direction independently, without forcing a restart.
  for (uint8_t phase = TACTIX_PHASE_SAVED; phase <= TACTIX_PHASE_ROTATE; ++phase)
    for (bool crossed : {false, true})
      for (bool returning : {false, true}) {
        const uint8_t stable = returning ? uint8_t(TACTIX_PHASE_SAVED) : phase;
        const uint8_t focused = returning ? phase : 0;
        const auto changed = run(false, crossed, stable, focused);
        assert(changed != baseline && changed == run(true, crossed, stable, focused));
      }
}

// A one-shot invitation may bring a complete legal pass forward. Ranking
// Walk above the ordinary slot exercises the same warmup and publication path.
void check_early_passes(const std::string &scratch) {
  struct Driver {
    uint8_t phase;
    bool completed = false;
    const Stats *stats = nullptr;
  };
  const auto run = [&](bool client, uint8_t phase, uint32_t view) {
    Driver driver{phase};
    Fixture f;
    f.name = "early-passes";
    f.dimacs = pigeonhole_dimacs(7, 6);
    f.configure = [&](DefaultStrategyConfig &c, Kernel &k) {
      driver.stats = &k.stats;
      search_fixture(c);
      c.rephase.walk_warmup = true;
      c.startup_count.enabled = false;
      c.branching.focused_phase_pattern = {1, -1};
    };
    const tactix_planner planner{&driver, [](void *state, const tactix_observation *o, tactix_plan *p) {
      auto &d = *static_cast<Driver *>(state);
      if (p) {
        assert(!o->history->reviews && o->native_due.rephase > 4);
        assert(o->native_due.probe == o->search.conflicts && o->native_due.eliminate == UINT64_MAX);
        p->search.phase = d.phase;
        p->review_ticks = UINT64_MAX;
        p->request = TACTIX_OFFER(TACTIX_SCHED_REPHASE) | TACTIX_OFFER(TACTIX_SCHED_PROBE) |
                     TACTIX_OFFER(TACTIX_SCHED_ELIMINATE);
        p->arm[TACTIX_SCHED_REPHASE].after_conflicts = 4;
        p->arm[TACTIX_SCHED_WALK].priority = 1;
        p->arm[TACTIX_SCHED_WALK].effort = 10;
        p->arm[TACTIX_SCHED_PROBE].after_conflicts = 5;
        p->arm[TACTIX_SCHED_ELIMINATE].after_conflicts = 6;
      } else {
        const auto &s = *o->history;
        assert(o->verdict == 20 && s.reviews == 1 && !s.plan.request);
        for (auto arm : {TACTIX_SCHED_WALK, TACTIX_SCHED_PROBE, TACTIX_SCHED_ELIMINATE})
          assert(s.accounts[arm].calls);
        assert(s.accounts[TACTIX_SCHED_WALK].adjusted);
        assert(d.stats->warmups && d.stats->warming_decisions);
        assert(s.installed.phase == d.phase && (d.phase != TACTIX_PHASE_ROTATE || s.rotations));
        d.completed = true;
      }
      return 1;
    }, nullptr, 0, view};
    const auto result = planned(f, scratch, client, planner);
    assert(driver.completed);
    return result;
  };
  for (uint8_t phase = TACTIX_PHASE_NATIVE; phase <= TACTIX_PHASE_ROTATE; ++phase) {
    const auto reference = run(false, phase, TACTIX_VIEW_FULL);
    assert(run(true, phase, TACTIX_VIEW_FULL) == reference);
    for (bool client : {false, true})
      assert(run(client, phase, TACTIX_VIEW_PROGRESS) == reference);
  }
}

// When startup hands the model constructor to Probe, it can finish the
// phase before the occurrence session opens.
void check_structured_terminal(const std::string &scratch) {
  Fixture f;
  f.name = "planned-structured-terminal";
  f.dimacs = {{1, 2}};
  f.configure = [](DefaultStrategyConfig &c, Kernel &) {
    search_fixture(c);
    c.startup_count.enabled = false;
    c.inprocess.structured_root_before_lucky = false;
    strategy::OnlineInvocation lucky;
    lucky.id = 1;
    lucky.rule = "Lucky";
    strategy::OnlineStrategyProgram root;
    root.sequence = {lucky};
    c.inprocess.structured_root_stages = {{root, strategy::BudgetExhaustionPolicy::Continue}};
  };
  unsigned completed = 0;
  const tactix_planner policy{&completed, [](void *state, const tactix_observation *o, tactix_plan *p) {
    if (p) p->omit_lucky = UINT32_MAX;
    else {
      const auto &s = *o->history;
      assert(o->verdict == 10 && !s.phase && s.startup && !s.lucky_runs);
      assert(s.accounts[TACTIX_SCHED_PROBE].calls == 1 && s.accounts[TACTIX_SCHED_STRUCTURE].calls);
      ++*static_cast<unsigned *>(state);
    }
    return 1;
  }, nullptr, 0, TACTIX_VIEW_FULL};
  const auto native = planned(f, scratch, false, policy);
  assert(planned(f, scratch, true, policy) == native && completed == 2);
}

// A copied Condition program and an exact ER request are independently
// selectable through both planned solve entry points.
void check_root_work(bool client, uint32_t view, unsigned selection, bool service = true) {
  tactix_c_handle *s = tactix_init();
  for (int lit : {1, 2, 0, 1, 2, 0, -1, 3, 0, -3, 4, 0})
    assert(!tactix_add_checked(s, lit));
  int clause[] = {1, 2}, witness[] = {1, 3, 4};
  tactix_online_condition_instance cube{clause, 2, witness, 3};
  tactix_online_step step{};
  step.step_id = 42;
  step.rule_id = tactix_rule_id("Condition");
  step.granularity = TACTIX_ONLINE_GRANULARITY_BATCH;
  step.repeat_mode = TACTIX_ONLINE_REPEAT_ONCE;
  step.repeat_limit = 1;
  step.work_unit = TACTIX_ONLINE_WORK_APPLICATIONS;
  step.budget_unlimited = 1;
  step.condition_instances = &cube;
  step.condition_instance_count = 1;
  // At a fixpoint only an explicit service consumes this step. An
  // ordinary Propagate is inapplicable and must not skip to Condition.
  tactix_online_step propagate{};
  propagate.step_id = 41;
  if (service) propagate.post_application = TACTIX_ONLINE_POST_PROPAGATE;
  propagate.rule_id = tactix_rule_id("Propagate");
  propagate.granularity = TACTIX_ONLINE_GRANULARITY_CANONICAL;
  propagate.repeat_mode = TACTIX_ONLINE_REPEAT_ONCE;
  propagate.repeat_limit = 1;
  propagate.work_unit = TACTIX_ONLINE_WORK_PROPAGATIONS;
  propagate.budget_unlimited = 1;
  const tactix_online_step steps[] = {propagate, step};
  tactix_online_program program{steps, 2, TACTIX_ONLINE_REPEAT_ONCE, 1};
  auto *e = tactix_online_executor_create(s);
  assert(e && !tactix_online_executor_configure(s, e, &program, 1, 0));
  const tactix_root_work menu[] = {{e, 0, 0, 0}, {nullptr, TACTIX_EXTENSION_AND, 1, 2}};
  struct Request { unsigned choice; bool service; } state{selection, service};
  auto choose = [](void *state, const tactix_observation *o, tactix_plan *plan) {
    auto &[choice, service] = *static_cast<Request *>(state);
    if (!plan) {
      const auto &r = o->history->last;
      assert(o->verdict == 10 && r.program == choice);
      if (service) {
        assert(r.applications == 1 && r.changed && r.complete);
        if (choice == 1) assert(r.step == 42);
        else assert(r.output > 4);
      } else {
        assert(r.status == TACTIX_ONLINE_INAPPLICABLE && !r.complete && !r.applications);
      }
      choice = 0;
    } else {
      for (auto &a : plan->arm) a.effort = -1;
      plan->arm[TACTIX_SCHED_PROGRAM].effort = 0;
      plan->program = choice;
      plan->advances = UINT32_MAX;
    }
    return 1;
  };
  const tactix_planner p{&state, choose, menu, 2, view};
  const int result = client ? tactix_default_solve_planned(s, nullptr, &p) : tactix_solve_planned(s, &p);
  if (selection <= 2) {
    assert(!state.choice && result == 10);
    assert((tactix_value(s, 1) == 1 || tactix_value(s, 2) == 2) &&
           (tactix_value(s, -1) == -1 || tactix_value(s, 3) == 3) &&
           (tactix_value(s, -3) == -3 || tactix_value(s, 4) == 4));
    assert(tactix_online_executor_consumed(e, 42) == (selection == 1 && service));
  } else assert(!result && state.choice == selection);
  tactix_online_executor_release(e);
  tactix_release(s);
}

// Exercise a scheduled program through a terminal action and the ordinary
// search continuation. The independent fixture checks both proof formats.
void planned_proof(const std::string &stem, const std::string &mode, bool client, bool sat, bool gate) {
  auto *s = tactix_init();
  if (mode != "none") {
    const int type = mode == "dsr" ? TACTIX_PROOF_DSR_BINARY :
                     mode == "pbp" ? TACTIX_PROOF_PBP : TACTIX_PROOF_AUTO;
    assert(!tactix_proof(s, (stem + ".proof").c_str(), type));
  }
  std::ofstream cnf(stem + ".cnf");
  cnf << "p cnf 2 " << (sat ? 3 : 4) << '\n';
  for (int a : {1, -1})
    for (int b : {2, -2}) {
      if (sat && a < 0 && b < 0) continue;
      cnf << a << ' ' << b << " 0\n";
      for (int lit : {a, b, 0}) assert(!tactix_add_checked(s, lit));
    }
  tactix_online_step step{};
  step.step_id = 27;
  step.rule_id = tactix_rule_id("BVE");
  step.granularity = TACTIX_ONLINE_GRANULARITY_COMPLETE_PASS;
  step.repeat_mode = TACTIX_ONLINE_REPEAT_ONCE;
  step.repeat_limit = 1;
  step.work_unit = TACTIX_ONLINE_WORK_BVE_TICKS;
  step.budget_unlimited = 1;
  const tactix_online_program program{&step, 1, TACTIX_ONLINE_REPEAT_ONCE, 1};
  auto *e = tactix_online_executor_create(s);
  assert(e && !tactix_online_executor_configure(s, e, &program, 1, 0));
  const tactix_root_work job{gate ? nullptr : e, TACTIX_EXTENSION_AND, 1, 2};
  const tactix_planner planner{&gate, [](void *data, const tactix_observation *o, tactix_plan *p) {
    if (p) {
      for (auto &a : p->arm) a.effort = -1;
      p->arm[TACTIX_SCHED_PROGRAM].effort = 0;
      p->program = 1;
      p->advances = UINT32_MAX;
    } else {
      const auto &r = o->history->last;
      assert(r.program == 1 && (o->verdict == 10 || o->verdict == 20));
      if (*static_cast<bool *>(data)) assert(r.output > 2);
      else assert(r.step == 27 && r.status != TACTIX_ONLINE_INAPPLICABLE);
      std::cout << o->verdict << ' ' << o->search.conflicts << ' ' << o->decisions << ' '
                << o->propagations << ' ' << r.status << ' ' << r.work << ' ' << r.applications << '\n';
    }
    return 1;
  }, &job, 1, TACTIX_VIEW_FULL};
  const int result = client ? tactix_default_solve_planned(s, nullptr, &planner)
                            : tactix_solve_planned(s, &planner);
  assert(result == (sat ? 10 : 20));
  if (sat)
    std::ofstream(stem + ".model") << tactix_value(s, 1) << ' ' << tactix_value(s, 2) << " 0\n";
  tactix_online_executor_release(e);
  tactix_release(s);
}

// Construction precedes Window. A Window-only suggestion is zero here,
// even though the first stage has a finite profile and can be shortened.
void check_graph_budget(const std::string &scratch) {
  const auto fixtures = action_map::fixtures();
  const auto it = std::find_if(fixtures.begin(), fixtures.end(), [](const auto &f) {
    return f.name == "graph-labeling-permutation";
  });
  assert(it != fixtures.end());
  unsigned completed = 0;
  const tactix_planner planner{&completed, [](void *state, const tactix_observation *o, tactix_plan *p) {
    if (p) p->arm[TACTIX_SCHED_GRAPH].effort = 1;
    else {
      const auto &a = o->history->accounts[TACTIX_SCHED_GRAPH];
      assert(o->verdict == 10 && a.calls == 1 && a.adjusted == 1);
      assert(a.last_native == 200000 && a.last_grant == 200);
      assert(a.work && a.work <= a.last_grant);
      ++*static_cast<unsigned *>(state);
    }
    return 1;
  }, nullptr, 0, TACTIX_VIEW_FULL};
  const auto native = planned(*it, scratch, false, planner);
  assert(planned(*it, scratch, true, planner) == native && completed == 2);
}

// Discovery can exhaust the startup budget before BVE sees a candidate.
// A false admission here leaves the verdict and trajectory unchanged.
void check_discovery_decline(const std::string &scratch) {
  Fixture f;
  f.name = "discovery-budget";
  f.dimacs = pigeonhole_dimacs(5, 4);
  f.configure = [](DefaultStrategyConfig &c, Kernel &) {
    search_fixture(c);
    c.inprocess.program = {{92, "BVE", strategy::InprocessPhase::Eliminate, true}};
    c.inprocess.initial_fast_elimination = true;
    c.inprocess.preprocess_initial_ticks = 10;
    c.inprocess.schedule_trace = true;
  };
  const auto transcript = [&](const Solver &solve) {
    FILE *log = std::tmpfile();
    const int saved = dup(STDERR_FILENO);
    std::fflush(stderr);
    assert(log && saved >= 0 && dup2(fileno(log), STDERR_FILENO) >= 0);
    std::string result = emit(f, scratch, solve);
    std::fflush(stderr);
    assert(dup2(saved, STDERR_FILENO) >= 0);
    close(saved);
    std::rewind(log);
    char line[1024];
    while (std::fgets(line, sizeof line, log))
      if (!std::strncmp(line, "[schedule] ", 11)) result += line;
    std::fclose(log);
    return result;
  };
  const std::string reference = transcript(solve_policy);
  assert(reference.find("[schedule] decline rule=BVE conflicts=0 meter=0 limit=1\n") !=
         std::string::npos);
  assert(transcript(solve_c) == reference && unported.empty());
}

} // namespace

int main(int argc, char **argv) {
  if (argc == 7 && !std::strcmp(argv[1], "--planned-proof")) {
    planned_proof(argv[2], argv[3], *argv[4] == 'c', *argv[5] == 's', *argv[6] == 'g');
    return 0;
  }
  const bool extended = argc > 1 && !std::strcmp(argv[1], "--extended");
  const bool observed = argc > 1 && !std::strcmp(argv[argc - 1], "--observed");
  const std::string scratch = scratch_dir();
  if (!extended && !observed) {
    check_forecasts();
    check_discovery_decline(scratch);
    check_planner(scratch);
    check_early_passes(scratch);
    check_structured_terminal(scratch);
    check_graph_budget(scratch);
    for (bool client : {false, true}) {
      for (uint32_t view : {TACTIX_VIEW_FULL, TACTIX_VIEW_PROGRESS}) {
        for (unsigned choice : {1u, 2u, 3u}) check_root_work(client, view, choice);
        check_root_work(client, view, 1, false);
      }
    }
  }
  int mismatches = 0, matched = 0;
  unsigned fx_cases = 0;
  double policy_seconds = 0, c_seconds = 0;
  const auto timed = [&](double &seconds, const Fixture &fixture, const Solver &solve) {
    const auto started = std::chrono::steady_clock::now();
    std::string line = emit(fixture, scratch, solve);
    seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    return line;
  };
  for (const Fixture &fixture : all_fixtures(extended)) {
    if (observed) {
      if (!extended && fixture.name == "first-fx-accept") {
        ++fx_cases;
        check_fx_plan(fixture, scratch);
      }
      // A passive reader must not change even the first FX invitation or delay.
      forecasts model{};
      const tactix_planner reader{&model, [](void *data, const tactix_observation *o, tactix_plan *p) {
        assert(o->history && o->history->reviews == static_cast<forecasts *>(data)->reviews);
        if (p) assert(!o->search.level);
        return forecast_review(data, o, p);
      }, nullptr, 0, TACTIX_VIEW_FULL};
      const auto reference = emit(fixture, scratch, solve_policy);
      const auto prior = mismatches;
      for (bool client : {false, true}) {
        model = {};
        if (planned(fixture, scratch, client, reader) != reference) {
          std::cout << fixture.name << " diverged with a passive planner, client=" << client << '\n';
          ++mismatches;
        }
      }
      if (fixture.name.starts_with("first-fx-") || fixture.name.starts_with("default-fx")) {
        for (auto solve : {solve_policy, solve_c}) {
          auto traced = emit(fixture, scratch, [solve](tactix_c_handle *s, DefaultStrategyConfig c) {
            c.inprocess.schedule_trace = true;
            return solve(s, c);
          });
          if (traced != reference) {
            std::cout << fixture.name << " diverged while tracing FX\n";
            ++mismatches;
          }
        }
      }
      if (prior == mismatches) ++matched;
      continue;
    }
    bool native_reached = false, c_reached = false;
    const auto record_reach = [&](const Solver &solve, bool &reached) -> Solver {
      return [&, solve](tactix_c_handle *s, const DefaultStrategyConfig &config) {
        const int verdict = solve(s, config);
        const auto &stats = api_detail::kernel_for_fixed_testing(s).stats;
        if (fixture.name.starts_with("early-walk"))
          reached = verdict == 10 && !stats.conflicts && stats.walks && stats.walk_steps &&
                    stats.walk_improved;
        else if (fixture.name.starts_with("graph-labeling-permutation"))
          reached = stats.graph_labeling_recognized && stats.graph_labeling_calls > 1 &&
                    stats.graph_labeling_work;
        else if (fixture.name.starts_with("affine-reasons-"))
          reached = (verdict == 10 || verdict == 20) && stats.affine_matrix_service_applied;
        else if (fixture.name.starts_with("first-fx-"))
          reached = stats.factor_fx_probes == 1 &&
                    stats.factor_fx_publications == fixture.name.starts_with("first-fx-accept");
        else if (fixture.name.starts_with("default-fx"))
          reached = stats.factor_fx_publications > 1;
        else if (fixture.name.starts_with("startup-matching"))
          reached = stats.counting_matching_unsat != 0;
        else if (fixture.name.starts_with("startup-quotient-sat"))
          reached = stats.affine_support_quotient_sat != 0;
        else if (fixture.name.starts_with("startup-quotient-unsat"))
          reached = stats.affine_support_quotient_unsat != 0;
        else
          reached = true;
        return verdict;
      };
    };
    const std::string reference = timed(policy_seconds, fixture, record_reach(solve_policy, native_reached));
    const std::string actual = timed(c_seconds, fixture, record_reach(solve_c, c_reached));
    if (!unported.empty()) {
      std::cout << fixture.name << ": unported '" << unported << "' (expected '')\n";
      ++mismatches;
      continue;
    }
    if (!(native_reached && c_reached)) {
      std::cout << fixture.name << ": expected action reached by native=" << native_reached
                << " C=" << c_reached << '\n';
      ++mismatches;
      continue;
    }
    if (reference != actual) {
      std::cout << fixture.name << " differs:\n  policy: " << reference
                << "\n  c:      " << actual << '\n';
      ++mismatches;
    } else {
      ++matched;
      if (std::getenv("TACTIX_CORRESPONDENCE_VERBOSE")) std::cout << actual << '\n';
    }
  }
  assert(fx_cases == unsigned(observed && !extended));
  rmdir(scratch.c_str());
  std::cout << "matched=" << matched << " unported=0"
            << " mismatches=" << mismatches << " policy-seconds=" << policy_seconds
            << " c-seconds=" << c_seconds << '\n';
  return mismatches ? 1 : 0;
}
