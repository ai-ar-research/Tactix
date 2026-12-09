#ifndef TACTIX_EXAMPLE_ROOT_STRATEGY_H
#define TACTIX_EXAMPLE_ROOT_STRATEGY_H

#include "tactix.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { TACTIX_ROOT_HANDOFF = 30 };

struct root_strategy_counts {
  uint64_t requests, eligible, effective, rounds;
};

struct root_strategy {
  const char *name;
  void *(*create)(void);
  void (*release)(void *);
  /* Begin a query against the append-only permanent input. */
  int (*begin)(void *, const int32_t *input, size_t words, int (*stop)(void *), void *);
  /* Run before assumptions are installed. The hook can pause for restoration.
   * TACTIX_ROOT_HANDOFF starts default search with the current query's options. */
  int (*run)(void *, tactix *, int (*stop)(void *), void *);
  struct root_strategy_counts (*counts)(const void *);
  /* Optional overrides to layer onto the caller's settings for this query. */
  const char *(*setting)(size_t index, const char **value);
};

extern const struct root_strategy cruxmiter_strategy, chvatal_strategy;
const struct root_strategy *find_root_strategy(const char *);

#ifdef __cplusplus
}
#endif
#endif
