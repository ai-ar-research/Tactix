#ifndef TACTIX_CHVATAL_PROGRAM_H
#define TACTIX_CHVATAL_PROGRAM_H
#include "tactix.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Original-input twin candidates, independently validated by public SR.
 * Link with libtactix or libtactix_ipasir for the program implementation.
 * The program owns pairs and continuation only, never a borrowed solver view.
 * Zero-initialize before first begin; release when its owner is destroyed. */
struct chvatal_formula {
  int *literals;
  size_t *starts;
  size_t clauses,literal_count;
  int variables;
};
struct chvatal_pair {int representative,twin;};
enum {CHVATAL_HANDOFF=30};
typedef struct chvatal_program {
  struct chvatal_pair *pairs;
  unsigned *pair_round;
  size_t pair_count,begin,end,index;
  unsigned rounds,stage,direction,count,after_collapse,after_analysis;
  int propagate,analyze,substitute,subsume,sr,result,reported;
  long long accepted,round_accepted;
  uint64_t revision,requests,eligible,effective,completed_rounds;
} chvatal_program;

#ifndef TACTIX_CHVATAL_STANDALONE
int chvatal_begin(chvatal_program *,const struct chvatal_formula *,int (*stop)(void *),void *);
/* Reset the schedule for the same permanent input. SR still validates each
 * candidate against this query's actual representation. */
void chvatal_reset(chvatal_program *);
void chvatal_release(chvatal_program *);
/* A nonzero hook suspends before the next public action. Root preprocessing
 * precedes A; the explicit default handoff installs assumptions. */
int chvatal_run(chvatal_program *,tactix *,int (*hook)(void *),void *,FILE *log);
#endif

#ifdef __cplusplus
}
#endif
#endif
