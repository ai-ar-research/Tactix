#include "root_strategy.h"

#include <string.h>

const struct root_strategy *find_root_strategy(const char *name) {
  const struct root_strategy *const strategies[] = {&cruxmiter_strategy, &chvatal_strategy};
  for (size_t i = 0; i < sizeof strategies / sizeof *strategies; ++i)
    if (!strcmp(name, strategies[i]->name)) return strategies[i];
  return NULL;
}
