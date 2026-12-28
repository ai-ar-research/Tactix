/* tactix-default [strategy options] [--auto-proof|--dsr|--pbp] [--reference] [--forecast] <cnf> [proof]: the
 * default strategy over tactix.h as a command-line solver (the last proof flag
 * wins); --reference runs the built-in strategy (tactix_solve) on the same
 * session for A/B comparison. Session setup follows `tactix <cnf> [proof]`
 * (src/main.cpp): Kissat's BVE gates, no retained structural provenance, and
 * its deferred startup lifetime. */
#include "tactix_default.h"
#include "forecast.h"

#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static volatile sig_atomic_t interrupted = 0;
static void on_signal(int signal_number) {
  (void)signal_number;
  interrupted = 1;
}

static int usage(void) {
  fprintf(stderr, "usage: tactix-default [strategy options] [--auto-proof|--dsr|--pbp] [--reference] [--forecast] <cnf> [proof]\n");
  printf("s UNKNOWN\n");
  return 1;
}

static void print_model(tactix *s) {
  const int variables = (int)tactix_observe(s, TACTIX_OBSERVE_INPUT_VARIABLES, 0);
  printf("v");
  for (int v = 1, column = 1; v <= variables; ++v) {
    const int literal = tactix_value(s, v) > 0 ? v : -v;
    column += printf(" %d", literal);
    if (column > 72 && v < variables) {
      printf("\nv");
      column = 1;
    }
  }
  printf(" 0\n");
}

static void report_forecast(const char *kind, int id, const forecast_series *f, const forecast_history *h) {
  if (!f->samples && (!h || (!h->batches && !h->unpaid))) return;
  printf("c forecast %s=%d samples=%" PRIu64 " hits=%" PRIu64 " work=%" PRIu64,
         kind, id, f->samples, f->hits, f->work);
  if (!strcmp(kind, "rule")) printf(" name=%s", tactix_rule_name(id));
  if (h)
    printf(" batches=%" PRIu64 " batched_calls=%" PRIu64 " unpaid=%" PRIu64,
           h->batches, h->batched_calls, h->unpaid);
  if (f->samples)
    printf(" probability=%.8g mean=%.8g", forecast_probability(f), (double)f->work / f->samples);
  if (f->samples > 1)
    printf(" brier=%.8g mae=%.8g", f->squared_error / (f->samples - 1),
           f->absolute_error / (f->samples - 1));
  putchar('\n');
}

int main(int argc, char **argv) {
  const char *cnf = NULL, *proof = NULL;
  tactix *s = tactix_init();
  int format = TACTIX_PROOF_AUTO, reference = 0, predict = 0;
  for (int i = 1; i < argc; ++i) {
    if (!strcmp(argv[i], "--auto-proof"))
      format = TACTIX_PROOF_AUTO;
    else if (!strcmp(argv[i], "--dsr"))
      format = TACTIX_PROOF_DSR_BINARY;
    else if (!strcmp(argv[i], "--pbp"))
      format = TACTIX_PROOF_PBP;
    else if (!strcmp(argv[i], "--reference"))
      reference = 1;
    else if (!strcmp(argv[i], "--forecast"))
      predict = 1;
    else if (!strncmp(argv[i], "--", 2) && strchr(argv[i], '=')) {
      const char *equals = strchr(argv[i], '=');
      char name[128] = "TACTIX_";
      const size_t length = (size_t)(equals - argv[i] - 2);
      if (length >= sizeof name - 7) { tactix_release(s); return usage(); }
      for (size_t j = 0; j < length; ++j) {
        char c = argv[i][j + 2];
        if (c == '-') name[j + 7] = '_';
        else if (c >= 'a' && c <= 'z') name[j + 7] = c - 'a' + 'A';
        else if (c >= '0' && c <= '9') name[j + 7] = c;
        else { tactix_release(s); return usage(); }
      }
      name[length + 7] = 0;
      if (tactix_set_default_option(s, name, equals + 1)) {
        tactix_release(s);
        return usage();
      }
    }
    else if (argv[i][0] == '-' && argv[i][1])
      { tactix_release(s); return usage(); }
    else if (!cnf)
      cnf = argv[i];
    else if (!proof)
      proof = argv[i];
    else
      { tactix_release(s); return usage(); }
  }
  if (!cnf) { tactix_release(s); return usage(); }
  signal(SIGINT, on_signal);
  signal(SIGTERM, on_signal);

  tactix_defer_startup_state(s);
  if (tactix_discard_structural_provenance(s) || (proof && tactix_proof(s, proof, format))) {
    fprintf(stderr, "tactix-default: cannot write proof to '%s'\n", proof);
    printf("s UNKNOWN\n");
    return 1;
  }
  FILE *input = fopen(cnf, "r");
  if (!input || tactix_read_dimacs(s, input)) {
    fprintf(stderr, "tactix-default: cannot read '%s'\n", cnf);
    printf("s UNKNOWN\n");
    return 1;
  }
  fclose(input);

  if (reference) tactix_set_interrupt(s, &interrupted);
  forecasts predictions = {0};
  const tactix_planner planner = {&predictions, forecast_review, NULL, 0, TACTIX_VIEW_PROGRESS};
  const tactix_planner *policy = predict ? &planner : NULL;
  const int verdict = reference ? tactix_solve_planned(s, policy)
                                : tactix_default_solve_planned(s, &interrupted, policy);
  if (predict) {
    printf("c forecast reviews=%" PRIu64 " active=%" PRIu64 "\n",
           predictions.reviews, predictions.active);
    for (int i = 1; i < TACTIX_SCHED_COUNT; ++i)
      report_forecast("arm", i, &predictions.arms[i].model, &predictions.arms[i]);
    for (int i = 0; i < TACTIX_PLAN_RULES; ++i)
      report_forecast("rule", i, &predictions.rules[i].model, &predictions.rules[i]);
    for (int i = 0; i < 2; ++i) report_forecast("stable", i, &predictions.search[i], NULL);
  }
  printf("c conflicts %llu\nc decisions %llu\nc propagations %llu\n",
         (unsigned long long)tactix_stat(s, TACTIX_STAT_CONFLICTS),
         (unsigned long long)tactix_stat(s, TACTIX_STAT_DECISIONS),
         (unsigned long long)tactix_stat(s, TACTIX_STAT_PROPAGATIONS));
  if (!reference && tactix_default_unported())
    printf("c unported %s\n", tactix_default_unported());
  /* tactix_status reports the verdict and completes its certificate. */
  if (verdict == 10 && tactix_status(s) == 10) {
    printf("s SATISFIABLE\n");
    print_model(s);
  } else if (verdict == 20 && tactix_status(s) == 20) {
    if (proof) printf("c proof-route %s\n", tactix_proof_route(s));
    printf("s UNSATISFIABLE\n");
  } else {
    printf("s UNKNOWN\n");
  }
  fflush(stdout);
  tactix_release(s);
  return verdict == 10 ? 10 : verdict == 20 ? 20 : 0;
}
