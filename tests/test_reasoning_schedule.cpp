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
  assert(tactix_schedule_next(&s, 7, 7, 1, 9) == 8);
  assert(tactix_schedule_next(&s, 7, 7, 0, 9) == 7);
  assert(tactix_schedule_next(&s, UINT64_MAX, UINT64_MAX, 1, UINT64_MAX) == UINT64_MAX);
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
  tactix_observation o{};
  o.search = {30, ticks, 0, 0, 0};
  tactix_schedule_settle(&s, o.search);
  assert(s.accounts[arm].share == 1000);
  if (s.ready) assert(tactix_schedule_review(&s, nullptr, o) == 1);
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
  tactix_observation o{};
  o.search = {40, 400, 0, 0, 0};
  tactix_schedule_settle(&s, o.search);
  assert(s.ready && s.accounts[arm].share == 1000);
  assert(tactix_schedule_review(&s, nullptr, o) == 1);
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
  assert(tactix_schedule_rule(&s, TACTIX_SCHED_ELIMINATE, -1, "BVE", 120, 30, 2) == 120);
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
    assert(tactix_schedule_rule(&s, TACTIX_SCHED_PROBE, -1, "Vivify", 120, 30, hits) == 120);
    tactix_schedule_slot(&s, -1, "Vivify", 30, 0, 120, 120, true, false, &hits);
  }
  assert(tactix_schedule_rule(&s, TACTIX_SCHED_PROBE, -1, "Vivify", 120, 30, hits) == 60);
  tactix_schedule_slot(&s, -1, "Vivify", 30, 0, 33, 120, true, false, &hits);
  assert(!hits);
}

TEST(reject_invalid_phase_before_installation) {
  tactix_schedule s{};
  const tactix_planner planner{nullptr, [](void *, const tactix_observation *, tactix_plan *p) {
    p->search.phase = TACTIX_PHASE_ROTATE + 1;
    return 1;
  }, nullptr, 0};
  assert(tactix_schedule_review(&s, &planner, {}) < 0);
  assert(!s.reviews && !s.external && !s.plan.search.phase);
}

TEST(standing_order_and_safe_reconsideration) {
  tactix_schedule s{};
  s.minimum = 500;
  unsigned choices = 0;
  const tactix_planner planner{&choices, [](void *v, const tactix_observation *o, tactix_plan *p) {
    auto &n = *static_cast<unsigned *>(v);
    assert(o->history->reviews == n && !o->search.level);
    ++n;
    if (n == 1) {
      p->arm[TACTIX_SCHED_REPHASE].effort = -1;
      p->arm[TACTIX_SCHED_ELIMINATE].priority = 1;
      p->arm[TACTIX_SCHED_ELIMINATE].after_conflicts = 12;
      p->arm[TACTIX_SCHED_PROBE].effort = 500;
      p->rule[5].effort = 250;
      p->rule[7].effort = -1;
      p->lucky_priority[20] = 10;
    }
    if (n == 3) p->search.branch = 255;
    return 1;
  }, nullptr, 0};
  tactix_observation o{};
  assert(tactix_schedule_review(&s, &planner, o) == 1);
  const unsigned offers = TACTIX_OFFER(TACTIX_SCHED_REPHASE) | TACTIX_OFFER(TACTIX_SCHED_PROBE) |
                          TACTIX_OFFER(TACTIX_SCHED_ELIMINATE);
  assert(tactix_schedule_next(&s, 2, 10, 1, 3) == 11);
  assert(tactix_schedule_select(&s, offers, {10, 0, 0, 0, 0}) == TACTIX_SCHED_PROBE);
  assert(tactix_schedule_select(&s, offers, {12, 0, 0, 0, 0}) == TACTIX_SCHED_ELIMINATE);
  assert(tactix_schedule_rule(&s, TACTIX_SCHED_PROBE, 5, "Rule", 160, 1, 0) == 40);
  assert(tactix_schedule_rule(&s, TACTIX_SCHED_PROBE, 6, "Rule", 160, 1, 0) == 80);
  assert(!tactix_schedule_admit(&s, 7, 0));
  s.plan.rule[8].after_conflicts = 2;
  assert(!tactix_schedule_admit(&s, 8, 1) && tactix_schedule_admit(&s, 8, 2));
  tactix_slot_order slots[] = {{0, 0}, {8, 1}, {-1, 2}, {8, 3}};
  s.plan.rule[8].priority = 1;
  tactix_schedule_order(&s, slots, 4);
  assert(slots[0].index == 1 && slots[1].index == 0 && slots[2].index == 2 && slots[3].index == 3);
  tactix_startup_settings settings{};
  settings.count = settings.ramsey = 1;
  auto window = tactix_schedule_window(settings, TACTIX_ORIGINAL);
  assert(tactix_schedule_owner(&s, &window)->instance == 20);
  assert(tactix_schedule_owner(&s, &window)->instance == 22);
  assert(tactix_schedule_owner(&s, &window)->instance == 19);
  assert(!tactix_schedule_owner(&s, &window));
  s.plan.advances = s.plan.program = 1;
  s.plan.arm[TACTIX_SCHED_PROGRAM].priority = 2;
  assert(!(tactix_schedule_services(&s, 1) & TACTIX_OFFER(TACTIX_SCHED_PROGRAM)));
  unsigned services = tactix_schedule_services(&s, 0);
  assert(tactix_schedule_take(&s, &services) == TACTIX_SCHED_PROGRAM);
  s.plan.advances = s.plan.program = 0;
  s.plan.arm[TACTIX_SCHED_ER].priority = 1;
  assert(tactix_schedule_take(&s, &services) == TACTIX_SCHED_ER);
  assert(tactix_schedule_take(&s, &services) == TACTIX_SCHED_AFFINE);
  assert(tactix_schedule_take(&s, &services) == TACTIX_SCHED_GRAPH);
  assert(!services && tactix_schedule_take(&s, &services) == TACTIX_SCHED_SEARCH);
  const tactix_schedule_choice stage{TACTIX_SCHED_STRUCTURE, 100, 60};
  tactix_schedule_sample x{}, y{};
  y.work = 35;
  y.results = 1;
  tactix_schedule_complete(&s, stage, x, y);
  x.work = 7; // A new allowance starts at zero.
  tactix_schedule_complete(&s, stage, {}, x);
  const auto &a = s.accounts[TACTIX_SCHED_STRUCTURE];
  assert(a.calls == 2 && a.publications == 1 && a.work == 42 && a.last_grant == 60);
  o.search = {5, 499, 0, 0, 0};
  assert(!tactix_schedule_review(&s, &planner, o));
  o.search = {5, 500, 0, 0, 2};
  assert(!tactix_schedule_review(&s, &planner, o));
  o.search.level = 0;
  assert(tactix_schedule_review(&s, &planner, o) == 1);
  o.search.ticks = 1001;
  assert(!tactix_schedule_review(&s, &planner, o));
  ++o.search.conflicts;
  assert(tactix_schedule_review(&s, &planner, o) < 0);
  assert(s.reviews == 2 && choices == 3 && !s.plan.search.branch && s.plan.rule[7].effort == -1);
}

TEST(same_conflict_search_and_cancelled_deferral) {
  tactix_schedule s{};
  s.adaptive = 1;
  const auto arm = TACTIX_SCHED_AFFINE_STEP;
  auto &a = s.accounts[arm];
  tactix_schedule_settle(&s, {3, 30, 0, 0, 0});
  a.share = 500;
  a.price = a.saving = 100;
  assert(!tactix_schedule_step(&s, {3, 40, 0, 0, 1}, false));
  assert(s.withheld && a.trial);
  for (unsigned i : {40, 60}) {
    tactix_schedule_sample b{};
    b.search = {3, i, 0, 0, 1};
    auto after = b;
    after.search.ticks += 3;
    tactix_schedule_complete(&s, {arm, 1, 1}, b, after);
    assert(!s.withheld && !a.trial);
  }
  tactix_schedule_settle(&s, {4, 80, 0, 0, 1});
  assert(a.later_ticks == 44 && a.later_conflicts == 1);
}

TEST(repeated_service_keeps_settled_evidence_until_review) {
  tactix_schedule s{};
  s.adaptive = 1;
  s.minimum = 250;
  tactix_observation o{};
  assert(tactix_schedule_review(&s, nullptr, o) == 1);
  tactix_schedule_settle(&s, {});
  const auto arm = TACTIX_SCHED_AFFINE_STEP;
  auto &a = s.accounts[arm];
  for (unsigned i : {1, 2, 3}) {
    tactix_schedule_sample b{};
    b.search = {i, 100*i, 0, 0, 1};
    assert(tactix_schedule_step(&s, b.search, false));
    auto end = b;
    end.work = end.cost = 100;
    tactix_schedule_complete(&s, {arm, 1, 1}, b, end);
  }
  assert(s.ready && a.share == 1000);
  o.search = {3, 325, 0, 0, 0};
  assert(tactix_schedule_checkpoint(&s, o.search));
  assert(tactix_schedule_review(&s, nullptr, o) == 1 && a.share == 500);
  assert(!a.credit && tactix_schedule_step(&s, o.search, false));
  tactix_schedule_sample before{};
  before.search = o.search;
  auto end = before;
  end.work = 1; // this sample rounds to zero ticks
  tactix_schedule_complete(&s, {arm, 1, 1}, before, end);
  assert(a.credit == 50 && a.share == 500 && a.price == 100);
  assert(a.calls == 4 && a.cost == 300 && s.proposals == 1);
  assert(!tactix_schedule_step(&s, o.search, false) && !a.credit);
  assert(a.trial && a.saving == 100 && a.skipped == 1);
  assert(tactix_schedule_step(&s, o.search, true));
}

TEST(nested_completion_excludes_action_work_once) {
  tactix_schedule s{};
  s.adaptive = 1;
  tactix_schedule_sample outer{}, inner{};
  outer.search = {3, 30, 0, 0, 0};
  inner.search = {5, 50, 0, 0, 0};
  tactix_schedule_begin_phase(&s, TACTIX_SCHED_PROBE, outer.search);
  auto end = inner;
  end.search = {6, 70, 0, 0, 0};
  const auto fx = TACTIX_SCHED_FACTOR, phase = TACTIX_SCHED_PROBE;
  tactix_schedule_complete(&s, {fx, 1, 1}, inner, end);
  end.search.ticks += 3;
  tactix_schedule_complete(&s, {phase, 1, 1}, outer, end);
  assert(!s.phase && s.start.conflicts == 6 && s.start.ticks == 73);
  assert(!s.ticks[0] && !s.conflicts[0]);
  assert(s.pending == (TACTIX_OFFER(fx) | TACTIX_OFFER(phase)));
  tactix_schedule_settle(&s, {7, 83, 0, 0, 0});
  assert(s.accounts[phase].later_ticks == 10 && s.accounts[fx].later_conflicts == 1);
  assert(s.ticks[0] == 10 && s.conflicts[0] == 1);
}

TEST(program_at_restart_is_not_search_progress) {
  tactix_schedule s{};
  s.adaptive = s.startup = 1;
  tactix_schedule_sample b{};
  b.search = {90, 730, 0, 0, 0};
  tactix_schedule_complete(&s, {TACTIX_SCHED_GRAPH, 1, 1}, b, b);
  assert(!s.accounts[TACTIX_SCHED_GRAPH].runs && !s.pending);
  tactix_schedule_start_search(&s, b.search);
  b.search = {93, 760, 0, 0, 0};
  tactix_schedule_complete(&s, {TACTIX_SCHED_ER, 1, 1}, b, b);
  auto end = b;
  end.search = {94, 815, 0, 0, 0};
  tactix_schedule_complete(&s, {TACTIX_SCHED_PROGRAM, 1, 1}, b, end);
  tactix_schedule_settle(&s, {96, 840, 0, 0, 0});
  const auto &a = s.accounts[TACTIX_SCHED_ER];
  assert(a.later_ticks == 25 && a.later_conflicts == 2 && s.ticks[0] == 55);
  assert(a.bundle == (TACTIX_OFFER(TACTIX_SCHED_ER) | TACTIX_OFFER(TACTIX_SCHED_PROGRAM)));
}

TEST(requests_are_early_once_and_keep_the_reduce_barrier) {
  tactix_schedule s{};
  s.external = 1;
  const auto probe = TACTIX_SCHED_PROBE;
  s.plan.request = TACTIX_OFFER(probe);
  s.plan.arm[probe].after_conflicts = 10;
  s.plan.arm[probe].priority = -2;
  assert(tactix_schedule_next(&s, 50, 80, 1, 70) == 10);
  assert(!tactix_schedule_early_pass(&s, 1, 9, 5));
  assert(!tactix_schedule_early_pass(&s, 1, 10, 10));
  assert(tactix_schedule_early_pass(&s, 1, 11, 10));
  assert(tactix_schedule_select(&s, s.plan.request, {11, 10, 0, 0, 0}) == probe);
  assert(!s.plan.request && tactix_schedule_next(&s, 50, 80, 1, 70) == 51);
  s.plan.arm[TACTIX_SCHED_WALK].priority = 1;
  assert(tactix_schedule_walk_slot(&s, false));
}

TEST(search_can_outrank_live_work) {
  tactix_schedule s{};
  s.external = 1;
  s.plan.arm[TACTIX_SCHED_SEARCH].priority = 1;
  assert(tactix_schedule_next(&s, 1, 1, 0, 1) == UINT64_MAX);
  const auto offers = TACTIX_OFFER(TACTIX_SCHED_PROBE) | TACTIX_OFFER(TACTIX_SCHED_ELIMINATE);
  assert(tactix_schedule_select(&s, offers, {}) == TACTIX_SCHED_SEARCH);
  s.plan.arm[TACTIX_SCHED_ELIMINATE].priority = 1;
  assert(tactix_schedule_select(&s, offers, {}) == TACTIX_SCHED_ELIMINATE);
  assert(tactix_schedule_next(&s, 1, 1, 0, 4) == 4);
}
