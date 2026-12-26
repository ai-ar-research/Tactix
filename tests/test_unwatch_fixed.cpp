// Remember the linked library's build mode before enabling test assertions.
#ifndef NDEBUG
#define TEST_DEBUG_AUDITS
#endif
#include "unit_test.hpp"
#include "rule_test_utils.hpp"
#include "tactix_c_api.hpp"
#include "api/api_internal.hpp"
#include <csignal>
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
template <class Check> static void expect_abort(Check check) {
  const pid_t child = fork();
  assert(child >= 0);
  if (!child) {
    const rlimit no_core{0, 0};
    assert(setrlimit(RLIMIT_CORE, &no_core) == 0);
    close(STDERR_FILENO);
    check();
    _exit(0);
  }
  int status = 0;
  assert(waitpid(child, &status, 0) == child);
  assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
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
  // Each child reads the setting for the first time at Decide.
  expect_abort([&] {
    setenv("TACTIX_CHECK_EXHAUSTIVE", "1", 1);
    tactix_decide(solver, 3);
  });
  setenv("TACTIX_CHECK_EXHAUSTIVE", "0", 1);
  assert(tactix_decide(solver, 3) == 0);
  expect_abort([&] {
    // Enumeration reaches the precheck without applying Restart.
    tactix_rule_instances(solver, tactix_rule_id("Restart"), nullptr, 0);
  });
  tactix_release(solver);
}
#endif

int main() {
  for (bool positive : {false, true})
    for (bool flushed : {false, true}) fixed_slot(positive, flushed);
#ifdef TEST_DEBUG_AUDITS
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
