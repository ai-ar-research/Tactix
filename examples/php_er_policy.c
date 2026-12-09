/* Recognize unary pigeonhole input, prove its extension definitions through
 * public regional root inference, then run the default strategy. */
#include "structure_support.h"

struct php {
  int holes;
  int **matrix;
  struct ints *columns;
};

static void append(struct ints *list, const int *values, size_t count) {
  if (!count) return;
  if (count > SIZE_MAX / sizeof(int) - list->size) exit(1);
  const size_t needed = list->size + count;
  if (needed > list->capacity) {
    size_t capacity = list->capacity ? list->capacity : 8;
    while (capacity < needed) {
      if (capacity > SIZE_MAX / sizeof(int) / 2) { capacity = needed; break; }
      capacity *= 2;
    }
    int *storage = realloc(list->at, capacity * sizeof *storage);
    if (!storage) exit(1);
    list->at = storage;
    list->capacity = capacity;
  }
  memcpy(list->at + list->size, values, count * sizeof *values);
  list->size = needed;
}

static void add(struct ints *list, int value) {
  append(list, &value, 1);
}

static void append_list(struct ints *list, const struct ints *other) {
  append(list, other->at, other->size);
}

static void free_lists(struct ints *lists, size_t count) {
  for (size_t i = 0; i < count; ++i) free(lists[i].at);
  free(lists);
}

static int **new_matrix(int rows, int columns) {
  int **matrix = xalloc(rows, sizeof *matrix);
  for (int i = 0; i < rows; ++i) matrix[i] = xalloc(columns, sizeof **matrix);
  return matrix;
}

static void free_matrix(int **matrix, int rows) {
  for (int i = 0; i < rows; ++i) free(matrix[i]);
  free(matrix);
}

static int token(FILE *in, char word[64]) {
  while (fscanf(in, "%63s", word) == 1) {
    if (strcmp(word, "c")) return 1;
    int c;
    do { c = fgetc(in); } while (c != EOF && c != '\n');
  }
  return 0;
}

static int number(FILE *in, long long *value) {
  char word[64], *end;
  if (!token(in, word)) return 0;
  errno = 0;
  *value = strtoll(word, &end, 10);
  return !errno && !*end;
}

static int compare_int(const void *left, const void *right) {
  const int a = *(const int *)left, b = *(const int *)right;
  return (a > b) - (a < b);
}

/* The implication graph stores DIMACS literals in its adjacency lists. */
static size_t node(int lit) {
  return 2 * (size_t)(abs(lit) - 1) + (lit < 0);
}

struct paths {
  const struct ints *edges;
  size_t nodes;
  uint32_t *stamp, generation;
  struct ints queue;
};

static void reachable(struct paths *path, int literal) {
  if (!++path->generation) {
    memset(path->stamp, 0, path->nodes * sizeof *path->stamp);
    ++path->generation;
  }
  path->queue.size = 0;
  add(&path->queue, literal);
  path->stamp[node(literal)] = path->generation;
  for (size_t head = 0; head < path->queue.size; ++head) {
    const struct ints *next = &path->edges[node(path->queue.at[head])];
    for (size_t i = 0; i < next->size; ++i) {
      const int target = next->at[i];
      if (path->stamp[node(target)] == path->generation) continue;
      path->stamp[node(target)] = path->generation;
      add(&path->queue, target);
    }
  }
}

static int reaches(const struct paths *path, int literal) {
  return path->stamp[node(literal)] == path->generation;
}

static int **recognize(const struct ints *rows, const int *ids, int variables, int holes,
                       const struct ints *edges) {
  int **matrix = new_matrix(holes + 1, holes);
  unsigned char *unused = xalloc(variables, sizeof *unused);
  struct paths path = {0};
  path.edges = edges;
  path.nodes = 2 * (size_t)variables;
  path.stamp = xalloc(path.nodes, sizeof *path.stamp);
  int valid = 0;

  for (int i = 0; i <= holes; ++i) {
    const int *row = rows[ids[i]].at;
    for (int j = 0; j < holes; ++j) {
      if (unused[row[j] - 1]) goto done;
      unused[row[j] - 1] = 1;
    }
  }

  memcpy(matrix[0], rows[ids[0]].at, holes * sizeof **matrix);
  for (int j = 0; j < holes; ++j) {
    reachable(&path, matrix[0][j]);
    for (int i = 1; i <= holes; ++i) {
      int match = 0;
      const int *row = rows[ids[i]].at;
      for (int k = 0; k < holes; ++k) {
        if (!reaches(&path, -row[k])) continue;
        if (match) goto done;
        match = row[k];
      }
      if (!match) goto done;
      matrix[i][j] = match;
    }
  }

  /* Verify a bijection per row and an exclusion for every pair in a column. */
  for (int i = 0; i <= holes; ++i) {
    for (int j = 0; j < holes; ++j) {
      const int lit = matrix[i][j];
      if (!unused[lit - 1]) goto done;
      unused[lit - 1] = 0;
      reachable(&path, lit);
      for (int k = i + 1; k <= holes; ++k)
        if (!reaches(&path, -matrix[k][j])) goto done;
    }
  }
  valid = 1;

done:
  free(path.queue.at);
  free(path.stamp);
  free(unused);
  if (valid) return matrix;
  free_matrix(matrix, holes + 1);
  return NULL;
}

static int find(int *parent, int variable) {
  while (parent[variable] != variable) {
    parent[variable] = parent[parent[variable]];
    variable = parent[variable];
  }
  return variable;
}

static struct ints *column_support(int **matrix, int holes, int variables, const struct ints *edges) {
  int *parent = xalloc(variables, sizeof *parent);
  int *column = xalloc(variables, sizeof *column);
  struct ints *support = xalloc(holes, sizeof *support);
  for (int v = 0; v < variables; ++v) {
    parent[v] = v;
    column[v] = -1;
  }
  for (size_t l = 0; l < 2 * (size_t)variables; ++l) {
    for (size_t i = 0; i < edges[l].size; ++i) {
      const int a = find(parent, (int)(l / 2));
      const int b = find(parent, abs(edges[l].at[i]) - 1);
      if (a != b) parent[a] = b;
    }
  }
  for (int j = 0; j < holes; ++j) column[find(parent, matrix[0][j] - 1)] = j;
  for (int v = 0; v < variables; ++v) {
    const int j = column[find(parent, v)];
    if (j >= 0) add(&support[j], v + 1);
  }
  free(column);
  free(parent);
  return support;
}

static struct php read_php(FILE *in) {
  struct php php = {0};
  char word[64];
  long long variables, count;
  if (!token(in, word) || strcmp(word, "p") || !token(in, word) || strcmp(word, "cnf") ||
      !number(in, &variables) || !number(in, &count) || variables < 1 || variables > INT_MAX ||
      count < 1 || count > INT_MAX)
    return php;

  const size_t nodes = 2 * (size_t)variables, widths = (size_t)variables + 1;
  struct ints *rows = xalloc(count, sizeof *rows);
  struct ints *positive = xalloc(widths, sizeof *positive);
  struct ints *edges = xalloc(nodes, sizeof *edges);
  for (int i = 0; i < count; ++i) {
    struct ints *row = &rows[i];
    for (;;) {
      long long lit;
      if (!number(in, &lit) || lit < -variables || lit > variables) goto done;
      if (!lit) break;
      add(row, (int)lit);
    }
    if (!row->size) goto done;
    qsort(row->at, row->size, sizeof *row->at, compare_int);
    for (size_t j = 1; j < row->size; ++j)
      if (row->at[j] == row->at[j - 1]) goto done;

    const int first = row->at[0];
    /* Positive binary pigeon rows are not capacity premises. */
    if (row->size == 2 && first < 0) {
      const int second = row->at[1];
      add(&edges[node(-first)], second);
      add(&edges[node(-second)], first);
    }
    if (row->size >= 2 && row->size < widths && first > 0)
      add(&positive[row->size], i);
  }
  if (token(in, word) || ferror(in)) goto done;
  for (size_t h = 2; h < widths && variables + (long long)h + 1 <= INT_MAX; ++h) {
    if (positive[h].size != h + 1) continue;
    php.matrix = recognize(rows, positive[h].at, (int)variables, (int)h, edges);
    if (!php.matrix) continue;
    php.holes = (int)h;
    php.columns = column_support(php.matrix, php.holes, (int)variables, edges);
    break;
  }

done:
  free_lists(edges, nodes);
  free_lists(positive, widths);
  free_lists(rows, count);
  return php;
}

struct inference {
  tactix *solver;
  int probe, sweep, prioritize;
  uint64_t definitions;
};

static int define(struct inference *run, int kind, int a, int b) {
  const int variable = tactix_define_extension(run->solver, kind, a, b);
  if (variable < 0) exit(1);
  ++run->definitions;
  return variable;
}

static void query(struct inference *run, int literal, const int *variables, size_t size, int local) {
  if (size > INT_MAX) exit(1);
  const int id = tactix_region_add(run->solver, variables, (int)size);
  if (id < 0 || tactix_region_queue(run->solver, local ? run->sweep : run->probe,
                                    literal, id, local ? 4096 : 0) ||
      (run->prioritize && tactix_bump_variable(run->solver, abs(literal), 1)))
    exit(1);
}

static int rule(const char *name) {
  for (int id = 0; id < tactix_rule_count(); ++id)
    if (!strcmp(tactix_rule_name(id), name)) return id;
  return -1;
}

static uint64_t definitions(tactix *s, struct php php, int prioritize) {
  struct inference run = {s, rule("Probe"), rule("Sweep"), prioritize, 0};
  if (tactix_regions_begin(s)) exit(1);
  int n = php.holes;
  int **matrix = php.matrix;
  struct ints *parent_cols = php.columns;
  struct ints *parent_rows = xalloc(n + 1, sizeof *parent_rows);
  for (int i = 0; i <= n; ++i) append(&parent_rows[i], matrix[i], n);

  int **prefix = new_matrix(n + 1, n), **capacity = new_matrix(n + 1, n);
  struct ints region = {0};
  /* Derive column-prefix AMO witnesses directly from the base encoding. */
  for (int j = 0; j < n; ++j) {
    prefix[0][j] = matrix[0][j];
    for (int i = 1; i <= n; ++i) {
      capacity[i][j] = define(&run, TACTIX_EXTENSION_AND, prefix[i - 1][j], matrix[i][j]);
      if (i < n) prefix[i][j] = define(&run, TACTIX_EXTENSION_OR, prefix[i - 1][j], matrix[i][j]);
      region.size = 0;
      append_list(&region, &parent_cols[j]);
      for (int r = 0; r < i; ++r) add(&region, prefix[r][j]);
      add(&region, capacity[i][j]);
      query(&run, capacity[i][j], region.at, region.size, 0);
      add(&parent_cols[j], capacity[i][j]);
      if (i < n) add(&parent_cols[j], prefix[i][j]);
    }
  }

  while (n > 1) {
    int **q = new_matrix(n, n - 1), **conjunction = new_matrix(n, n - 1);
    int **child_prefix = new_matrix(n, n - 1), **child_capacity = new_matrix(n, n - 1);
    struct ints *child_cols = xalloc(n - 1, sizeof *child_cols);
    struct ints *child_rows = xalloc(n, sizeof *child_rows);
    for (int i = 0; i < n; ++i) {
      for (int j = 0; j < n - 1; ++j) {
        conjunction[i][j] = define(&run, TACTIX_EXTENSION_AND, matrix[i][n - 1], matrix[n][j]);
        q[i][j] = define(&run, TACTIX_EXTENSION_OR, matrix[i][j], conjunction[i][j]);
        add(&child_cols[j], q[i][j]);
        add(&child_rows[i], q[i][j]);
      }
    }
    int *guard = xalloc(n, sizeof *guard), *right = xalloc(n, sizeof *right);
    int *right_and = xalloc(n, sizeof *right_and), *difference = xalloc(n, sizeof *difference);
    for (int j = 0; j < n - 1; ++j) {
      const int b = matrix[n][j];
      child_prefix[0][j] = right[0] = q[0][j];
      right_and[0] = conjunction[0][j];
      for (int i = 1; i < n - 1; ++i) {
        child_prefix[i][j] = define(&run, TACTIX_EXTENSION_OR, child_prefix[i - 1][j], q[i][j]);
        add(&child_cols[j], child_prefix[i][j]);
      }
      /* Prove prefix-versus-last-pigeon exclusions backward, starting at
       * the existing AMO witness for the full parent prefix. */
      guard[n - 1] = capacity[n][j];
      for (int i = n - 2; i >= 0; --i) {
        guard[i] = define(&run, TACTIX_EXTENSION_AND, prefix[i][j], b);
        const int vars[] = {prefix[i][j], prefix[i + 1][j], b, guard[i], guard[i + 1]};
        query(&run, guard[i], vars, sizeof vars / sizeof *vars, 1);
      }
      for (int i = 1; i < n; ++i) {
        const int common[] = {child_prefix[i - 1][j], q[i][j], conjunction[i][j],
          matrix[i][j], matrix[i][n - 1], b, prefix[i][j], prefix[i - 1][j],
          prefix[i][n - 1], prefix[i - 1][n - 1], right[i - 1], right_and[i - 1]};
        region.size = 0;
        append(&region, common, sizeof common / sizeof *common);
        if (i > 1) add(&region, difference[i - 1]);
        const size_t common_size = region.size;
        if (i < n - 1) {
          /* Use the previous prefix implication to prove the next one with
           * unit propagation on the two cases of b. */
          right_and[i] = define(&run, TACTIX_EXTENSION_AND, prefix[i][n - 1], b);
          right[i] = define(&run, TACTIX_EXTENSION_OR, prefix[i][j], right_and[i]);
          difference[i] = define(&run, TACTIX_EXTENSION_AND, child_prefix[i][j], -right[i]);
          const int vars[] = {child_prefix[i][j], right_and[i], right[i], difference[i]};
          append(&region, vars, sizeof vars / sizeof *vars);
          query(&run, difference[i], region.at, region.size, 1);
        }
        const int collision = define(&run, TACTIX_EXTENSION_AND, child_prefix[i - 1][j], q[i][j]);
        child_capacity[i][j] = collision;
        add(&child_cols[j], collision);
        region.size = common_size;
        const int vars[] = {capacity[i][j], capacity[i][n - 1], guard[i], collision};
        append(&region, vars, sizeof vars / sizeof *vars);
        query(&run, collision, region.at, region.size, 1);
      }
    }
    free(guard);
    free(right);
    free(right_and);
    free(difference);

    for (int i = 0; i < n; ++i) {
      int summary = q[i][0];
      if (n == 2) {
        summary = define(&run, TACTIX_EXTENSION_OR, summary, summary);
        add(&child_rows[i], summary);
      } else {
        for (int j = 1; j < n - 1; ++j) {
          summary = define(&run, TACTIX_EXTENSION_OR, summary, q[i][j]);
          add(&child_rows[i], summary);
        }
      }
      region.size = 0;
      append_list(&region, &parent_rows[i]);
      append_list(&region, &parent_rows[n]);
      append_list(&region, &parent_cols[n - 1]);
      append_list(&region, &child_rows[i]);
      append(&region, conjunction[i], n - 1);
      query(&run, -summary, region.at, region.size, 0);
    }

    free_matrix(conjunction, n);
    free_matrix(matrix, n + 1);
    free_matrix(prefix, n + 1);
    free_matrix(capacity, n + 1);
    free_lists(parent_cols, n);
    free_lists(parent_rows, n + 1);
    matrix = q;
    prefix = child_prefix;
    capacity = child_capacity;
    parent_cols = child_cols;
    parent_rows = child_rows;
    --n;
  }

  free(region.at);
  free_matrix(matrix, n + 1);
  free_matrix(prefix, n + 1);
  free_matrix(capacity, n + 1);
  free_lists(parent_cols, n);
  free_lists(parent_rows, n + 1);
  return run.definitions;
}

int main(int argc, char **argv) {
  if (argc < 2 || argc > 4) {
    fprintf(stderr, "usage: %s INPUT.cnf [PROOF] [--prioritize]\n", argv[0]);
    return 1;
  }
  const char *proof = NULL;
  int prioritize = 0;
  for (int i = 2; i < argc; ++i) {
    if (!strcmp(argv[i], "--prioritize") && !prioritize) prioritize = 1;
    else if (!proof && argv[i][0] != '-') proof = argv[i];
    else return 1;
  }

  FILE *input = fopen(argv[1], "r");
  if (!input) return 1;
  const struct php php = read_php(input);
  if (!php.matrix || fseek(input, 0, SEEK_SET)) {
    fputs("unsupported input: expected unary PHP with binary AMO implications\n", stderr);
    fclose(input);
    if (php.matrix) {
      free_matrix(php.matrix, php.holes + 1);
      free_lists(php.columns, php.holes);
    }
    return 1;
  }

  tactix *s = tactix_init();
  if (!s || (proof && tactix_proof(s, proof, TACTIX_PROOF_PBP)) || tactix_read_dimacs(s, input)) {
    fclose(input);
    free_matrix(php.matrix, php.holes + 1);
    free_lists(php.columns, php.holes);
    tactix_release(s);
    return 1;
  }
  const uint64_t count = definitions(s, php, prioritize);
  printf("c php-er definitions=%" PRIu64 " prioritized=%d\n", count, prioritize);
  fflush(stdout);
  const int result = tactix_solve(s);
  printf("c php-er queries=%" PRIu64 " units=%" PRIu64 " lemmas=%" PRIu64 " ticks=%" PRIu64 "\n",
         tactix_stat(s, TACTIX_STAT_REGION_QUERIES), tactix_stat(s, TACTIX_STAT_REGION_UNITS),
         tactix_stat(s, TACTIX_STAT_REGION_LEMMAS), tactix_stat(s, TACTIX_STAT_REGION_TICKS));
  puts(result == 20 ? "s UNSATISFIABLE" : result == 10 ? "s SATISFIABLE" : "s UNKNOWN");
  tactix_release(s);
  fclose(input);
  return result == 10 || result == 20 ? result : 1;
}
