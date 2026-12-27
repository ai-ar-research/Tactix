// Remember the linked library's build mode before enabling test assertions.
#ifndef NDEBUG
#define TEST_DEBUG_AUDITS
#endif
#include "unit_test.hpp"
#include "rule_test_utils.hpp"
#include "tactix_c_api.hpp"
#include "api/api_internal.hpp"
#include "policies/heuristics.hpp"
#include <csignal>
#include <cstdio>
#include <cstring>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

static unsigned copies(const Kernel &k, Lit lit, Ref ref) {
  unsigned n = 0;
  for (const WatchEntry w : k.watches.entries(lit))
    n += !w.binary() && w.ref() == ref;
  return n;
}

static void fixed_slot(bool positive, bool flushed) {
  Kernel k = kernel_with_vars(6);
  const Lit slot = internalize(positive ? 1 : -1);
  const Ref ref = add_large_clause(k, {slot, internalize(2), internalize(3)});
  const Ref start = add_external_clause(k, {4, 5, 6}, true, 3);
  kernel_assign_unit(k, internalize(1));
  if (flushed) {
    kernel_delete_clause(k, clause_at(k.arena, start));
    kernel_collect_garbage(k, start);
  }
  assert(copies(k, slot, ref) == (flushed ? 0u : 1u));
  kernel_unwatch_large(k, slot, ref);
  assert(copies(k, slot, ref) == 0);
  assert(copies(k, internalize(2), ref) == 1);
  kernel_check_invariants(k);
}

#ifdef TEST_DEBUG_AUDITS
template <class Check>
static void expect_abort(Check check, const char *diagnostic = nullptr) {
  FILE *log = std::tmpfile();
  assert(log);
  const pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    const rlimit no_core{0, 0};
    assert(setrlimit(RLIMIT_CORE, &no_core) == 0);
    assert(dup2(fileno(log), STDERR_FILENO) == STDERR_FILENO);
    check();
    _exit(0);
  }
  int status = 0;
  assert(waitpid(child, &status, 0) == child);
  assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
  if (diagnostic) {
    std::rewind(log);
    char message[4096] = {};
    assert(std::fread(message, 1, sizeof(message) - 1, log));
    assert(std::strstr(message, diagnostic));
  }
  std::fclose(log);
}

static void check_mixed_lists() {
  Kernel k = kernel_with_vars(4);
  const Lit a = internalize(1), b = internalize(2);
  add_external_clause(k, {1, 3, 4});
  add_external_clause(k, {1, 2});
  assert(!k.watches.heads[a].binaries_first());
  kernel_check_invariants(k);
  expect_abort([&] {
    k.watches.heads[a].size = 1; // truncated large entry
    kernel_check_search_invariants(k);
  }, "p != range.last");
  kernel_assign_decision(k, negate(a));
  k.propagate_head = k.trail.size(); // simulate a missed binary implication
  for (Lit missing : {a, b})
    expect_abort([&] {
      k.watches.compact(missing, [](WatchEntry w) { return !w.binary(); });
      kernel_check_search_invariants(k);
    }, "unit binary");
  expect_abort([&] { kernel_check_invariants(k); }, "unit binary");
  expect_abort([&] {
    k.large_watches_connected = false;
    kernel_check_search_invariants(k);
  }, "unit binary");
  expect_abort([&] {
    kernel_assign_decision(k, negate(b));
    k.propagate_head = k.trail.size();
    kernel_check_search_invariants(k);
  }, "falsified binary");
  for (bool *debt : {&k.pending.valid, &k.conflict_valid, &k.inconsistent}) {
    *debt = true;
    kernel_check_search_invariants(k);
    *debt = false;
  }
  kernel_assign_decision(k, b);
  k.propagate_head = k.trail.size();
  kernel_check_invariants(k);
}

static void check_suspended_clause() {
  Kernel k = kernel_with_vars(3);
  const Ref ref = add_external_clause(k, {1, 2, 3});
  kernel_assign_decision(k, internalize(-1));
  kernel_assign_decision(k, internalize(-2));
  k.propagate_head = k.trail.size();
  expect_abort([&] { kernel_check_invariants(k); }, "unit large clause");
  k.large_watches_connected = false;
  kernel_check_search_invariants(k);
  k.large_watches_connected = true;
  k.stashed_pivot = 0;
  for (Ref *slot : {&k.stashed_clause, &k.stashed_negative_parent}) {
    *slot = ref;
    kernel_check_search_invariants(k);
    *slot = INVALID_REF;
  }
  k.stashed_pivot = INVALID_VAR;
  expect_abort([&] { kernel_check_search_invariants(k); }, "unit large clause");
}

static void check_inverse_maps() {
  Kernel k = kernel_with_vars(4);
  ScopedHeuristics h(k);
  kernel_check_invariants(k);
  expect_abort([&] {
    k.external_to_internal.push_back(0);
    kernel_check_search_invariants(k);
  }, "std::count");
  expect_abort([&] {
    k.compact_import_order[1] = k.compact_import_order[0];
    heuristics_check(k);
  }, "positions[order[i]]");
  for (Var stale : {0u, 3u})
    expect_abort([&] {
      k.compact_import_order.pop_back();
      k.compact_import_position[3] = stale;
      heuristics_check(k);
    }, "order[i] == v");
  expect_abort([&] {
    k.h->links[k.h->queue_last].next = k.h->queue_first;
    heuristics_check(k);
  }, "prev == previous");
  expect_abort([&] {
    k.h->scores.stack = {0, 0};
    k.h->scores.pos[0] = 0;
    heuristics_check(k);
  }, "scores.pos[v] == pos");
}

static void check_search_boundaries() {
  Kernel k = kernel_with_vars(5);
  const Lit a = internalize(1), b = internalize(2);
  const Ref ref = add_external_clause(k, {1, 2, 3});
  add_external_clause(k, {1, 2, 4}); // same two lists, different clause
  kernel_check_invariants(k);
  for (const Lit lit : {a, b})
    expect_abort([&] {
      kernel_unwatch_large(k, lit, ref);
      kernel_check_invariants(k);
    });

  kernel_assign_decision(k, negate(a));
  kernel_assign_decision(k, negate(b));
  kernel_check_search_invariants(k); // propagation is still owed
  expect_abort([&] {
    k.propagate_head = k.trail.size(); // simulate a missed nonroot unit
    kernel_check_search_invariants(k);
  });
  assert(!kernel_propagate(k));
  kernel_check_search_invariants(k);
  expect_abort([&] {
    k.assigned[var_of(internalize(4))].reason = ref;
    kernel_check_search_invariants(k);
  });
  expect_abort([&] {
    for (Lit &lit : *clause_at(k.arena, ref))
      if (lit == internalize(3))
        lit = negate(lit); // all false and the implied literal is missing
    kernel_check_search_invariants(k);
  });

  Kernel binary = kernel_with_vars(2);
  add_external_clause(binary, {1, 2});
  binary.watches.compact(a, [](WatchEntry) { return false; });
  kernel_assign_decision(binary, negate(a));
  assert(!kernel_propagate(binary) && !binary.values[b]);
  expect_abort([&] { kernel_check_search_invariants(binary); });
}

static void check_public_boundaries() {
  auto *solver = tactix_init();
  for (int lit : {1, 2, 3, 0})
    tactix_add(solver, lit);
  assert(tactix_status(solver) == 0);
  Kernel &k = api_detail::kernel_for_fixed_testing(solver);
  const auto [ref, clause] = *arena_records(k.arena).begin();
  kernel_unwatch_large(k, clause->lits[0], ref);
  tactix_online_step step{};
  step.step_id = 1;
  step.rule_id = tactix_rule_id("Propagate");
  step.granularity = TACTIX_ONLINE_GRANULARITY_CANONICAL;
  step.repeat_mode = TACTIX_ONLINE_REPEAT_ONCE;
  step.repeat_limit = 1;
  step.work_unit = TACTIX_ONLINE_WORK_PROPAGATIONS;
  step.budget_unlimited = 1;
  tactix_online_program program{&step, 1, TACTIX_ONLINE_REPEAT_ONCE, 1};
  assert(!tactix_online_configure(solver, &program, 1, TACTIX_ONLINE_RECONFIGURE_RESET));
  tactix_online_result result{};
  // Each child reads the setting at its first public search boundary.
  expect_abort([&] {
    setenv("TACTIX_CHECK_EXHAUSTIVE", "1", 1);
    tactix_decide(solver, 3);
  });
  expect_abort([&] {
    setenv("TACTIX_CHECK_EXHAUSTIVE", "1", 1);
    kernel_assign_decision(k, kernel_internalize(k, 3));
    tactix_online_advance(solver, &result);
  });
  setenv("TACTIX_CHECK_EXHAUSTIVE", "0", 1);
  assert(tactix_decide(solver, 3) == 0);
  tactix_online_step restart = step;
  restart.step_id = 2;
  restart.rule_id = tactix_rule_id("Restart");
  restart.work_unit = TACTIX_ONLINE_WORK_APPLICATIONS;
  const tactix_online_step pair[] = {step, restart};
  tactix_online_program sequence{pair, 2, TACTIX_ONLINE_REPEAT_ONCE, 1};
  assert(!tactix_online_configure(solver, &sequence, 2, TACTIX_ONLINE_RECONFIGURE_RESET));
  expect_abort([&] { tactix_online_advance(solver, &result); });
  step.post_application = TACTIX_ONLINE_POST_PROPAGATE;
  assert(!tactix_online_configure(solver, &program, 3, TACTIX_ONLINE_RECONFIGURE_RESET));
  expect_abort([&] { tactix_online_advance(solver, &result); });
  step.post_application = TACTIX_ONLINE_POST_NONE;
  assert(!tactix_online_configure(solver, &program, 4, TACTIX_ONLINE_RECONFIGURE_RESET));
  assert(!tactix_online_advance(solver, &result));
  assert(result.applications == 1 && result.rule_id == static_cast<uint32_t>(step.rule_id));
  expect_abort([&] {
    // The next call has no application and must run the full audit.
    tactix_online_advance(solver, &result);
  });
  expect_abort([&] {
    // Enumeration reaches the precheck without applying Restart.
    tactix_rule_instances(solver, tactix_rule_id("Restart"), nullptr, 0);
  });
  k.watches.push_large(clause->lits[0], clause->lits[1], ref);
  kernel_check_invariants(k);
  expect_abort([&] {
    ++k.assigned[var_of(k.trail.back())].trail;
    tactix_solve(solver);
  });
  step = restart;
  assert(!tactix_online_configure(solver, &program, 5, TACTIX_ONLINE_RECONFIGURE_RESET));
  expect_abort([&] {
    // The full restart erases this trail entry. Only a precheck can see it.
    ++k.assigned[var_of(k.trail.back())].trail;
    tactix_online_advance(solver, &result);
  });
  assert(!tactix_online_advance(solver, &result));
  assert(result.applications == 1 && k.level == 0);
  tactix_release(solver);
}
#endif

int main() {
  for (bool positive : {false, true})
    for (bool flushed : {false, true}) fixed_slot(positive, flushed);
#ifdef TEST_DEBUG_AUDITS
  check_mixed_lists();
  check_suspended_clause();
  check_inverse_maps();
  check_search_boundaries();
  check_public_boundaries();
  for (int assigned : {0, 1, -1})
    expect_abort([&] {
      Kernel k = kernel_with_vars(3);
      const Ref ref = add_external_clause(k, {1, 2, 3});
      if (assigned) kernel_assign_decision(k, internalize(assigned));
      kernel_unwatch_large(k, internalize(1), ref);
      kernel_unwatch_large(k, internalize(1), ref); // absent, not fixed
    });
#endif
  puts("test_unwatch_fixed OK");
}
