#include "unit_test.hpp"
#include "tactix_schedule.h"

TEST(native_priority_deadlines_and_watermarks) {
  tactix_schedule s{};
  tactix_schedule_clock clock{};
  assert(tactix_schedule_due(&clock, true, 0, UINT64_MAX));
  assert(!tactix_schedule_due(&clock, false, 0, UINT64_MAX));
  clock.rounds = 1;
  clock.next_conflicts = 7;
  assert(!tactix_schedule_due(&clock, true, 7, 3));
  assert(tactix_schedule_due(&clock, false, 7, 3));
  assert(!tactix_schedule_due(&clock, false, 8, 8));
  assert(!tactix_schedule_material(&clock, false, 1, 0, 0, 0));
  assert(tactix_schedule_material(&clock, true, 1, 0, 0, 0));
  assert(tactix_schedule_material(&clock, false, 0, 0, 1, 0));
  assert(tactix_schedule_deadline(7, 7, 1, 9) == 8);
  assert(tactix_schedule_deadline(7, 7, 0, 9) == 7);
  assert(tactix_schedule_deadline(UINT64_MAX, UINT64_MAX, 1, UINT64_MAX) == UINT64_MAX);
  const auto phases = TACTIX_OFFER(TACTIX_SCHED_PROBE) | TACTIX_OFFER(TACTIX_SCHED_ELIMINATE);
  assert(tactix_schedule_select(&s, phases, {}) == TACTIX_SCHED_PROBE);
  assert(tactix_schedule_select(&s, phases | TACTIX_OFFER(TACTIX_SCHED_REPHASE), {}) ==
         TACTIX_SCHED_REPHASE);
  assert(tactix_schedule_select(&s, 0, {}) == TACTIX_SCHED_SEARCH);
  for (unsigned i = 1; i < TACTIX_SCHED_COUNT; ++i) {
    const auto arm = static_cast<tactix_schedule_arm>(i);
    s.accounts[i].share = 1;
    assert(tactix_schedule_select(&s, TACTIX_OFFER(i), {}) == arm);
    assert(tactix_schedule_budget(&s, arm, UINT64_MAX, 0).grant == UINT64_MAX);
  }
  assert(tactix_schedule_nominate(&s, 1, 0));
  s.adaptive = true;
  assert(!tactix_schedule_nominate(&s, 1, 0));
  assert(tactix_schedule_nominate(&s, 0, 0));
  assert(tactix_schedule_nominate(&s, 1, 1));
}

namespace {
tactix_schedule history(tactix_schedule_arm arm, bool changed = false, unsigned ticks = 300) {
  tactix_schedule s{};
  s.adaptive = 1;
  tactix_schedule_settle(&s, {});
  for (unsigned i : {1, 2}) {
    tactix_schedule_sample sample{};
    sample.search = {10 * i, 100 * i, 0, 0};
    assert(tactix_schedule_select(&s, TACTIX_OFFER(arm), sample.search) == arm);
    const auto choice = tactix_schedule_budget(&s, arm, 100, sample.search.conflicts);
    assert(choice.grant == 100);
    auto after = sample;
    after.cost = 100;
    after.work = 100;
    after.edits = changed;
    tactix_schedule_complete(&s, choice, sample, after);
  }
  tactix_schedule_settle(&s, {30, ticks, 0, 0});
  return s;
}
} // namespace

TEST(cost_immediate_and_subsequent_value) {
  for (const auto arm : {TACTIX_SCHED_WALK, TACTIX_SCHED_AFFINE, TACTIX_SCHED_GRAPH,
                         TACTIX_SCHED_FACTOR, TACTIX_SCHED_PROBE, TACTIX_SCHED_ELIMINATE}) {
    auto s = history(arm), useful = history(arm, true), faster = history(arm, false, 250);
    assert(tactix_schedule_budget(&s, arm, 100, 30).grant == 50);
    assert(tactix_schedule_budget(&s, arm, 0, 30).grant == 0);
    assert(tactix_schedule_budget(&s, arm, UINT64_MAX, 30).grant == UINT64_MAX / 2);
    assert(tactix_schedule_budget(&useful, arm, 100, 30).grant == 100);
    assert(tactix_schedule_budget(&faster, arm, 100, 30).grant == 100);
    tactix_schedule_sample sample{};
    sample.search = {30, 300, 0, 0};
    tactix_schedule_complete(&s, tactix_schedule_budget(&s, arm, 100, 30), sample, sample);
    tactix_schedule_settle(&s, {40, 451, 0, 0});
    assert(s.accounts[arm].blocked);
  }
}

TEST(timing_and_atomicity) {
  auto s = history(TACTIX_SCHED_PROBE);
  const unsigned probe = TACTIX_OFFER(TACTIX_SCHED_PROBE);
  assert(tactix_schedule_select(&s, probe, {30, 300, 0, 0}) == TACTIX_SCHED_SEARCH);
  assert(tactix_schedule_select(&s, probe, {34, 340, 0, 0}) == TACTIX_SCHED_SEARCH);
  assert(tactix_schedule_select(&s, probe, {35, 350, 0, 0}) == TACTIX_SCHED_PROBE);
  auto &a = s.accounts[TACTIX_SCHED_ER];
  a.share = 500;
  a.price = 100;
  a.saving = 50;
  const unsigned er = TACTIX_OFFER(TACTIX_SCHED_ER);
  assert(tactix_schedule_select(&s, er, {}) == TACTIX_SCHED_ER);
  assert(tactix_schedule_select(&s, er, {}) == TACTIX_SCHED_SEARCH);
  assert(tactix_schedule_select(&s, er, {}) == TACTIX_SCHED_ER);
  assert(tactix_schedule_fx(&s, {}, 120, 1, 1).arm == TACTIX_SCHED_SEARCH);
  assert(tactix_schedule_fx(&s, {}, 120, 1, 0).arm == TACTIX_SCHED_FX);
  assert(tactix_schedule_rule(&s, TACTIX_SCHED_ELIMINATE, "BVE", 120, 30).grant == 120);
}
