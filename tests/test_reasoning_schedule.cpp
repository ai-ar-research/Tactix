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
    sample.search = {10 * i, 100 * i, 0, 0, 0};
    assert(tactix_schedule_select(&s, TACTIX_OFFER(arm), sample.search) == arm);
    const auto choice = tactix_schedule_budget(&s, arm, 100, sample.search.conflicts);
    assert(choice.grant == 100);
    auto after = sample;
    after.cost = 100;
    after.work = 100;
    after.edits = changed;
    tactix_schedule_complete(&s, choice, sample, after);
  }
  tactix_schedule_settle(&s, {30, ticks, 0, 0, 0});
  return s;
}
} // namespace

TEST(cost_immediate_and_subsequent_value) {
  for (const auto arm : {TACTIX_SCHED_WALK, TACTIX_SCHED_AFFINE, TACTIX_SCHED_GRAPH,
                         TACTIX_SCHED_PROBE, TACTIX_SCHED_ELIMINATE}) {
    auto s = history(arm), useful = history(arm, true), faster = history(arm, false, 250);
    assert(tactix_schedule_budget(&s, arm, 100, 30).grant == 50);
    assert(tactix_schedule_budget(&s, arm, 0, 30).grant == 0);
    assert(tactix_schedule_budget(&s, arm, UINT64_MAX, 30).grant == UINT64_MAX / 2);
    assert(tactix_schedule_budget(&useful, arm, 100, 30).grant == 100);
    assert(tactix_schedule_budget(&faster, arm, 100, 30).grant == 100);
    tactix_schedule_sample sample{};
    sample.search = {30, 300, 0, 0, 0};
    tactix_schedule_complete(&s, tactix_schedule_budget(&s, arm, 100, 30), sample, sample);
    tactix_schedule_settle(&s, {40, 451, 0, 0, 0});
    assert(s.accounts[arm].blocked);
  }
}

TEST(one_observation_per_search_interval) {
  tactix_schedule s{};
  s.adaptive = 1;
  tactix_schedule_settle(&s, {});
  const auto arm = TACTIX_SCHED_WALK;
  auto run = [&](unsigned conflict, bool productive, uint64_t grant = 100) {
    tactix_schedule_sample before{};
    before.search = {conflict, 10 * conflict, 0, 0, 0};
    tactix_schedule_settle(&s, before.search);
    auto after = before;
    after.results = productive;
    after.work = after.cost = grant;
    tactix_schedule_complete(&s, {arm, 100, grant}, before, after);
  };
  run(10, true);
  run(10, false);
  run(20, false);
  run(20, false);
  tactix_schedule_settle(&s, {30, 300, 0, 0, 0});
  assert(tactix_schedule_budget(&s, arm, 100, 30).grant == 100);
  run(30, false);
  tactix_schedule_settle(&s, {40, 400, 0, 0, 0});
  const auto cut = tactix_schedule_budget(&s, arm, 100, 40);
  assert(cut.grant < cut.native);
  run(40, false, cut.grant);
  run(40, false);
  const auto &a = s.accounts[arm];
  assert(a.trial && a.adjusted == 1 && a.calls == 7 && !a.idle);
  tactix_schedule_settle(&s, {50, 600, 0, 0, 0});
  assert(a.blocked);
}

TEST(phase_and_root_service_cadence) {
  tactix_schedule_curve curve{100, 13, 25, 9., 5., 0., 1.};
  assert(tactix_schedule_interval(curve, 0, true) == 13);
  assert(tactix_schedule_interval(curve, 1, false) == 25);
  tactix_schedule_service clock{};
  tactix_schedule_advance(&clock, curve, 10);
  assert(clock.occurrences == 1 && clock.next_conflicts == 35);
  tactix_schedule_advance(&clock, curve, UINT64_MAX - 10);
  assert(clock.next_conflicts == UINT64_MAX);
  tactix_schedule_judge(&clock, false);
  tactix_schedule_judge(&clock, false);
  assert(clock.delay_count == 2);
  tactix_schedule_judge(&clock, true);
  assert(clock.delay_count == 1);
  assert(tactix_schedule_reference({}, 100, 300, 50) == 300);
  assert(tactix_schedule_reference({1, 20, 0, 0, 0}, 100, 300, 50) == 50);
  assert(tactix_schedule_reference({1, 200, 0, 0, 0}, 100, 300, 50) == 100);
}

TEST(timing_and_atomicity) {
  auto s = history(TACTIX_SCHED_PROBE);
  const unsigned probe = TACTIX_OFFER(TACTIX_SCHED_PROBE);
  assert(tactix_schedule_select(&s, probe, {30, 300, 0, 0, 10}) == TACTIX_SCHED_PROBE);
  assert(!s.accounts[TACTIX_SCHED_PROBE].resume);
  assert(tactix_schedule_select(&s, probe, {30, 300, 0, 0, 0}) == TACTIX_SCHED_SEARCH);
  assert(tactix_schedule_select(&s, probe, {34, 340, 0, 0, 0}) == TACTIX_SCHED_SEARCH);
  assert(tactix_schedule_select(&s, probe, {35, 350, 0, 0, 0}) == TACTIX_SCHED_PROBE);
  auto &a = s.accounts[TACTIX_SCHED_ER];
  a.share = 500;
  a.price = 100;
  a.saving = 50;
  tactix_schedule replay{};
  const auto native = tactix_schedule_er(&replay, {});
  assert(native.batch.grant == 1 && !native.smaller_row);
  const auto admitted = tactix_schedule_er(&s, {});
  assert(admitted.batch.arm == TACTIX_SCHED_ER && admitted.smaller_row);
  const auto paused = tactix_schedule_er(&s, {});
  assert(!paused.batch.grant && !paused.smaller_row);
  assert(tactix_schedule_er(&s, {}).batch.grant == 1);
  assert(tactix_schedule_rule(&s, TACTIX_SCHED_ELIMINATE, "BVE", 120, 30, 2) == 120);
  assert(tactix_schedule_budget(&s, TACTIX_SCHED_COUNT, 87, 0).grant == 0);
  s.accounts[TACTIX_SCHED_AFFINE_STEP] = a;
  s.accounts[TACTIX_SCHED_AFFINE_STEP].share = 500;
  s.accounts[TACTIX_SCHED_AFFINE_STEP].saving = a.price;
  assert(tactix_schedule_step(&s, {}, true));
  assert(!tactix_schedule_step(&s, {}, false));
}

TEST(independent_shared_meters_and_renewals) {
  auto s = history(TACTIX_SCHED_FACTOR);
  const tactix_schedule_progress p = {30, 300, 0, 0, 0};
  assert(!s.accounts[TACTIX_SCHED_FACTOR].saving);
  assert(tactix_schedule_budget(&s, TACTIX_SCHED_FACTOR, 120, 30).grant == 120);
  const auto plain = tactix_schedule_factor(&s, p, 120, false);
  assert(plain.factor.grant == 120 && plain.fx.arm == TACTIX_SCHED_SEARCH);
  assert(plain.preview);
  tactix_schedule replay{};
  assert(!tactix_schedule_factor(&replay, p, 120, false).preview);
  assert(!tactix_schedule_factor(&s, {}, 120, false).preview);
  assert(!tactix_schedule_factor(&s, p, 0, true).preview);
  assert(!tactix_schedule_growth(0, 9, 2).grant);
  assert(!tactix_schedule_growth(1, 9, 0).grant);
  assert(!tactix_schedule_growth(1, 0, 2).grant);
  const auto price = tactix_schedule_growth(1, UINT64_MAX, 2);
  assert(price.grant == UINT64_MAX && price.per_column == UINT64_MAX / 2 + 1);
  const auto resumed = tactix_schedule_factor(&s, {}, 120, true);
  assert(resumed.factor.grant == 120 && resumed.fx.arm == TACTIX_SCHED_FX);
  assert(tactix_schedule_factor(&s, {}, 120, false).fx.arm == TACTIX_SCHED_SEARCH);
  const auto full = tactix_schedule_factor(&s, p, 120, true);
  assert(full.factor.grant == 120 && full.fx.arm == TACTIX_SCHED_FX);
  auto &fx = s.accounts[TACTIX_SCHED_FX];
  fx.share = 500;
  fx.saving = fx.price = 50;
  const auto ordinary = tactix_schedule_factor(&s, p, 120, true);
  assert(ordinary.factor.grant == 120 && ordinary.fx.arm == TACTIX_SCHED_SEARCH);
  assert(tactix_schedule_renew(&s, 100, 15, 30, 42, 1, 1, 1) == 87);
  assert(tactix_schedule_renew(&s, 100, 15, 30, 42, 0, 0, 0) == 30);
  assert(tactix_schedule_renew(&s, 100, 15, 30, 42, UINT64_MAX, 1, 1) == 100);
  assert(tactix_schedule_renew(&s, UINT64_MAX, UINT64_MAX, 30, 42, 1, 0, 0) == UINT64_MAX);
  s = history(TACTIX_SCHED_PROBE);
  unsigned hits = 0;
  for (int i = 0; i < 2; ++i) {
    assert(tactix_schedule_rule(&s, TACTIX_SCHED_PROBE, "Vivify", 120, 30, hits) == 120);
    tactix_schedule_slot(&s, "Vivify", 30, 120, 120, true, &hits);
  }
  assert(tactix_schedule_rule(&s, TACTIX_SCHED_PROBE, "Vivify", 120, 30, hits) == 60);
  tactix_schedule_slot(&s, "Vivify", 30, 33, 120, true, &hits);
  assert(!hits);
}
