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
    assert(tactix_schedule_select(&s, TACTIX_OFFER(i), {}) == arm);
    assert(tactix_schedule_budget(&s, arm, UINT64_MAX, 0).grant == UINT64_MAX);
  }
}

TEST(capped_grant_exposes_cost_effects_and_later_search) {
  tactix_schedule s{};
  s.external = 1;
  const auto arm = TACTIX_SCHED_PROBE;
  s.plan.arm[arm].effort = 250;
  tactix_schedule_start_search(&s, {});
  tactix_schedule_sample before{};
  before.search = {10, 100, 0, 0, 0};
  before.setup = 2;
  auto after = before;
  after.cost = 7;
  after.work = 8;
  after.edits = 1;
  const auto choice = tactix_schedule_budget(&s, arm, 40, 10);
  tactix_schedule_complete(&s, choice, before, after);
  const auto &a = s.accounts[arm];
  assert(a.calls == 1 && a.adjusted == 1 && a.last_grant == 10 && a.last_native == 40);
  assert(a.cost == 9 && a.work == 8 && a.publications == 1);
  tactix_schedule_settle(&s, {14, 160, 0, 0, 0});
  assert(a.bundle == TACTIX_OFFER(arm) && a.later_ticks == 60 && a.later_expected == 40);
  assert(tactix_schedule_budget(&s, arm, 40, 14).grant == 10);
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
  tactix_schedule s{};
  s.external = 1;
  s.plan.arm[TACTIX_SCHED_PROBE].after_conflicts = 35;
  const unsigned probe = TACTIX_OFFER(TACTIX_SCHED_PROBE);
  assert(tactix_schedule_select(&s, probe, {34, 340, 0, 0, 0}) == TACTIX_SCHED_SEARCH);
  assert(tactix_schedule_select(&s, probe, {35, 350, 0, 0, 0}) == TACTIX_SCHED_PROBE);
  s.plan.er_smaller_row = 1;
  tactix_schedule replay{};
  const auto native = tactix_schedule_er(&replay, {});
  assert(native.batch.grant == 1 && !native.smaller_row);
  const auto admitted = tactix_schedule_er(&s, {});
  assert(admitted.batch.arm == TACTIX_SCHED_ER && admitted.smaller_row);
  s.plan.arm[TACTIX_SCHED_ER].effort = -1;
  const auto paused = tactix_schedule_er(&s, {});
  assert(!paused.batch.grant && !paused.smaller_row);
  s.plan.arm[TACTIX_SCHED_ER].effort = 0;
  assert(tactix_schedule_er(&s, {}).batch.grant == 1);
  assert(tactix_schedule_rule(&s, TACTIX_SCHED_ELIMINATE, -1, "BVE", 120, 30) == 120);
  assert(tactix_schedule_budget(&s, TACTIX_SCHED_COUNT, 87, 0).grant == 0);
  s.plan.arm[TACTIX_SCHED_AFFINE_STEP].effort = -1;
  assert(tactix_schedule_step(&s, {}, true));
  assert(!tactix_schedule_step(&s, {}, false));
}

TEST(independent_shared_meters_and_renewals) {
  tactix_schedule s{};
  s.external = 1;
  s.plan.factor_preview = 1;
  const tactix_schedule_progress p = {30, 300, 0, 0, 0};
  assert(tactix_schedule_budget(&s, TACTIX_SCHED_FACTOR, 120, 30).grant == 120);
  const auto plain = tactix_schedule_factor(&s, p, 120, false);
  assert(plain.factor.grant == 120 && plain.fx.arm == TACTIX_SCHED_SEARCH);
  assert(plain.preview && !plain.defer_fx);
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
  assert(full.factor.grant == 120 && full.fx.arm == TACTIX_SCHED_FX && !full.defer_fx);
  s.plan.arm[TACTIX_SCHED_FX].effort = -1;
  const auto ordinary = tactix_schedule_factor(&s, p, 120, true);
  assert(ordinary.factor.grant == 120 && ordinary.fx.arm == TACTIX_SCHED_SEARCH && ordinary.defer_fx);
  assert(tactix_schedule_renew(&s, 100, 15, 30, 42, 1, 1, 1) == 87);
  assert(tactix_schedule_renew(&s, 100, 15, 30, 42, 0, 0, 0) == 30);
  assert(tactix_schedule_renew(&s, 100, 15, 30, 42, UINT64_MAX, 1, 1) == 100);
  assert(tactix_schedule_renew(&s, UINT64_MAX, UINT64_MAX, 30, 42, 1, 0, 0) == UINT64_MAX);
  s.plan.rule[1].effort = 500;
  assert(tactix_schedule_rule(&s, TACTIX_SCHED_PROBE, 1, "Vivify", 120, 30) == 60);
  tactix_schedule_slot(&s, 1, "Vivify", 30, 10, 33, 70, true, false);
  assert(s.rules[1].granted == 60 && s.rules[1].work == 23 && s.rules[1].runs == 1);
}

TEST(explicit_lookup_and_preview_settings) {
  tactix_schedule s{};
  assert(!tactix_schedule_review(&s, nullptr, {}));
  assert(!s.reviews && !s.external);
  for (unsigned option : {0u, 1u}) {
    tactix_planner invalid{&option, [](void *v, const tactix_observation *, tactix_plan *p) {
      (*static_cast<unsigned *>(v) ? p->er_smaller_row : p->factor_preview) = 2;
      return 1;
    }, nullptr, 0, TACTIX_VIEW_FULL};
    assert(tactix_schedule_review(&s, &invalid, {}) == -1);
    assert(!s.reviews && !s.plan.er_smaller_row && !s.plan.factor_preview);
  }
  const tactix_planner planner{nullptr, [](void *, const tactix_observation *, tactix_plan *p) {
    p->er_smaller_row = p->factor_preview = 1;
    return 1;
  }, nullptr, 0, TACTIX_VIEW_FULL};
  assert(tactix_schedule_review(&s, &planner, {}) == 1);
  assert(tactix_schedule_er(&s, {}).smaller_row);
  assert(tactix_schedule_factor(&s, {1, 1, 0, 0, 0}, 1, true).preview);
}

TEST(reject_invalid_phase_before_installation) {
  tactix_schedule s{};
  const tactix_planner planner{nullptr, [](void *, const tactix_observation *, tactix_plan *p) {
    p->search.phase = TACTIX_PHASE_ROTATE + 1;
    return 1;
  }, nullptr, 0, TACTIX_VIEW_FULL};
  assert(tactix_schedule_review(&s, &planner, {}) < 0);
  assert(!s.reviews && !s.external && !s.plan.search.phase);
}

TEST(reject_mismatched_or_unknown_view_before_callback) {
  tactix_schedule s{};
  unsigned calls = 0;
  tactix_planner p{&calls, [](void *data, const tactix_observation *, tactix_plan *) {
    ++*static_cast<unsigned *>(data);
    return 1;
  }, nullptr, 0, TACTIX_VIEW_PROGRESS};
  tactix_observation o{};
  assert(tactix_schedule_review(&s, &p, o) == -1);
  o.view = p.view = TACTIX_VIEW_PROGRESS + 1;
  assert(tactix_schedule_review(&s, &p, o) == -1);
  assert(!calls && !s.reviews && !s.external);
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
  }, nullptr, 0, TACTIX_VIEW_FULL};
  tactix_observation o{};
  assert(tactix_schedule_review(&s, &planner, o) == 1);
  const unsigned offers = TACTIX_OFFER(TACTIX_SCHED_REPHASE) | TACTIX_OFFER(TACTIX_SCHED_PROBE) |
                          TACTIX_OFFER(TACTIX_SCHED_ELIMINATE);
  assert(tactix_schedule_next(&s, 2, 10, 1, 3) == 11);
  assert(tactix_schedule_select(&s, offers, {10, 0, 0, 0, 0}) == TACTIX_SCHED_PROBE);
  assert(tactix_schedule_select(&s, offers, {12, 0, 0, 0, 0}) == TACTIX_SCHED_ELIMINATE);
  assert(tactix_schedule_rule(&s, TACTIX_SCHED_PROBE, 5, "Rule", 160, 1) == 40);
  assert(tactix_schedule_rule(&s, TACTIX_SCHED_PROBE, 6, "Rule", 160, 1) == 80);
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

TEST(same_conflict_search_excludes_both_calls) {
  tactix_schedule s{};
  s.external = 1;
  const auto arm = TACTIX_SCHED_AFFINE_STEP;
  auto &a = s.accounts[arm];
  tactix_schedule_settle(&s, {3, 30, 0, 0, 0});
  for (unsigned i : {40, 60}) {
    tactix_schedule_sample b{};
    b.search = {3, i, 0, 0, 1};
    auto after = b;
    after.search.ticks += 3;
    tactix_schedule_complete(&s, {arm, 1, 1}, b, after);
  }
  tactix_schedule_settle(&s, {4, 80, 0, 0, 1});
  assert(a.later_ticks == 44 && a.later_conflicts == 1);
}

TEST(nested_completion_excludes_action_work_once) {
  tactix_schedule s{};
  s.external = 1;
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
  s.external = s.startup = 1;
  tactix_schedule_sample b{};
  b.search = {90, 730, 0, 0, 0};
  tactix_schedule_complete(&s, {TACTIX_SCHED_GRAPH, 1, 1}, b, b);
  assert(s.accounts[TACTIX_SCHED_GRAPH].calls == 1 && !s.pending);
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
