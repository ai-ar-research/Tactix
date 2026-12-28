#include "unit_test.hpp"
#include "tactix_c_api.hpp"
#include "tactix_plan.h"
#include "tactix_schedule.h"
#include "api/api_internal.hpp"
#include "policies/default_policy.hpp"
#include "query_test_support.hpp"

#include <unordered_set>

using namespace tactix::session;

// A client signal stays installed across native solves. A session can
// independently request termination without writing into that signal.
static void interrupt_solve(bool borrowed, uint32_t view) {
  auto [history, query] = query_test::Query({{1, 2}, {-1, 3}, {-2, 4}});
  volatile sig_atomic_t owner = 0;
  DefaultPolicy policy;
  std::vector<std::pair<std::string, std::string>> options;
  auto *s = borrowed ? static_cast<tactix_c_handle *>(
                          api_detail::create_query_execution(query, policy, options, &owner))
                     : tactix_init();
  assert(s);
  if (!borrowed)
    for (int lit : {1, 2, 0, -1, 3, 0, -2, 4, 0}) tactix_add(s, lit);
  struct Request {
    volatile sig_atomic_t flag = 1;
    int final = -1;
    bool clear_on_finish = false;
    uint32_t view = 0;
  } request;
  request.view = view;
  request.clear_on_finish = borrowed;
  const tactix_planner planner{
      &request, [](void *data, const tactix_observation *o, tactix_plan *plan) {
        auto &r = *static_cast<Request *>(data);
        assert(o->view == r.view);
        if (o->view == TACTIX_VIEW_PROGRESS)
          assert(!o->clauses && !o->applicable && !o->lucky);
        if (plan) r.flag = 1;
        else {
          r.final = o->verdict;
          if (r.clear_on_finish) r.flag = 0;
        }
        return 1;
      }, nullptr, 0, view};
  assert(!tactix_set_interrupt(s, &request.flag));
  assert(!tactix_solve(s));
  assert(!tactix_solve_planned(s, &planner));
  assert(request.flag && !owner);
  request.flag = 0;
  request.final = -1;
  assert(!tactix_solve_planned(s, &planner));
  assert(!owner && request.final == 0);
  if (borrowed) {
    tactix_strategy_state state{};
    assert(!tactix_read_strategy_state(s, &state));
    assert(!state.stopped && state.query_status == static_cast<int>(QuerySolveStatus::Interrupted));
    query.set_terminate(nullptr, [](void *) { return 1; });
    assert(!tactix_solve(s));
    assert(owner && !request.flag);
    api_detail::destroy_query_execution(s);
  } else {
    assert(request.flag);
    assert(!tactix_set_interrupt(s, nullptr));
    assert(tactix_schedule_observe(s).view == TACTIX_VIEW_FULL);
    assert(tactix_solve(s) == 10);
    tactix_release(s);
  }
}

int main() {
  for (uint32_t view : {TACTIX_VIEW_FULL, TACTIX_VIEW_PROGRESS}) {
    interrupt_solve(false, view);
    interrupt_solve(true, view);
  }
  auto [history, query] = query_test::Query({{1, 2}, {-1, 3}, {-2, 4}});
  volatile sig_atomic_t previous_stop = 0, session_stop = 0, custom_stop = 0;
  uint64_t previous_ticks = 0;
  const std::unordered_set<uint32_t> previous_retention{0};
  DefaultPolicy policy;
  std::vector<std::pair<std::string, std::string>> options;
  {
    Kernel &kernel = *query.kernel(query.ticket());
    auto *view = static_cast<tactix_c_handle *>(
        api_detail::create_query_execution(query, policy, options, &session_stop));
    assert(view && api_detail::query_execution_settled(view));
    assert(!tactix_support(view, TACTIX_SUPPORT_ENTER_INPROCESS_PHASE,
                          TACTIX_PHASE_ELIMINATE));
    assert(!tactix_support(view, TACTIX_SUPPORT_OPEN_OCCURRENCE_SESSION, 0));
    assert(!tactix_bve_schedule_open(view));
    assert(kernel.bve_score_update_hook && kernel.bve_occurrence_count_image);
    api_detail::destroy_query_execution(view);
    assert(!kernel.bve_score_update_hook && !kernel.bve_score_update_state);
    assert(!kernel.bve_occurrence_count_image && !kernel.dense);
  }
  // Session::unknown discards an abandoned Eliminate epoch before replay.
  query.discard_epoch();
  assert(query.replay(history) == ReplayStatus::Ok);
  Kernel &kernel = *query.kernel(query.ticket());
  kernel.stop = &previous_stop;
  kernel.interrupt = &previous_stop;
  kernel.tick_sink = &previous_ticks;
  kernel.substitute_retention = &previous_retention;
  auto *view = static_cast<tactix_c_handle *>(
      api_detail::create_query_execution(query, policy, options, &session_stop));
  assert(view && api_detail::query_execution_settled(view));
  assert(kernel.stop == &session_stop && !kernel.interrupt);
  assert(!tactix_support(view, TACTIX_SUPPORT_ENTER_INPROCESS_PHASE,
                        TACTIX_PHASE_ELIMINATE));
  assert(!tactix_support(view, TACTIX_SUPPORT_OPEN_OCCURRENCE_SESSION, 0));
  assert(!tactix_bve_schedule_open(view));
  assert(!tactix_support(view, TACTIX_SUPPORT_LEAVE_INPROCESS_PHASE, 0));
  assert(tactix_bve_schedule_next(view) == TACTIX_INSTANCE_CANONICAL);
  assert(api_detail::query_execution_settled(view));
  assert(api_detail::strategy_configuration(view).inprocess.bce_parameters.preserve_query);
  assert(!tactix_set_interrupt(view, &custom_stop));
  assert(kernel.stop == &session_stop && kernel.interrupt == &custom_stop);
  assert(!tactix_install_tick_attribution(view, TACTIX_STAT_PROBE_TICKS));
  assert(!tactix_support(view, TACTIX_SUPPORT_STARTUP_RETENTION, 1));
  assert(!api_detail::query_execution_settled(view));
  api_detail::destroy_query_execution(view);
  assert(kernel.substitute_retention == &previous_retention);
  assert(kernel.stop == &previous_stop && kernel.tick_sink == &previous_ticks);
  assert(kernel.interrupt == &previous_stop);
  const auto probe_ticks = kernel.stats.probe_ticks;
  const auto retained_ticks = previous_ticks;
  kernel_charge_ticks(kernel, 7);
  assert(previous_ticks == retained_ticks + 7 && kernel.stats.probe_ticks == probe_ticks);
  assert(query_test::drive(query, history, false) == 10);
  assert(query.check_model(query.ticket()).status == ModelStatus::Valid);
}
