// A small version control system: blobs by hash, commits with parents,
// branches, merge bases and merges.
// RUN: %convert %s
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct blob {
  uint64_t hash;
  char *data;
  struct blob *chain;
} blob;
typedef struct {
  char *path;
  const blob *content;
} entry;
typedef struct commit {
  int id;
  char *message;
  entry *entries;
  int count;
  struct commit *parents[2];
  int mark;
  struct commit *older; /* all commits, newest first */
} commit;
typedef struct branch {
  char *name;
  commit *tip;
  struct branch *next;
} branch;
typedef struct {
  blob *blobs[32];
  int nblobs;
  commit *commits;
  branch *branches, *head;
  entry *index;
  int count, cap;
  int next_id, mark;
} repo;

static void *check(void *p) {
  if (!p) {
    perror("vcs");
    exit(1);
  }
  return p;
}

static const blob *store(repo *r, const char *data) {
  uint64_t h = 14695981039346656037u;
  for (const char *p = data; *p; p++)
    h = (h ^ (unsigned char)*p) * 1099511628211u;
  blob **bucket = &r->blobs[h % 32];
  for (blob *b = *bucket; b; b = b->chain)
    if (b->hash == h && strcmp(b->data, data) == 0)
      return b;
  blob *b = check(malloc(sizeof *b));
  b->hash = h;
  b->data = check(strdup(data));
  b->chain = *bucket;
  *bucket = b;
  r->nblobs++;
  return b;
}

static int find(const entry *e, int n, const char *path) {
  int lo = 0, hi = n;
  while (lo < hi) {
    int mid = (lo + hi) / 2;
    int c = strcmp(e[mid].path, path);
    if (c == 0)
      return mid;
    if (c < 0)
      lo = mid + 1;
    else
      hi = mid;
  }
  return ~lo;
}

static void add(repo *r, const char *path, const char *data) {
  const blob *b = store(r, data);
  int at = find(r->index, r->count, path);
  if (at >= 0) {
    r->index[at].content = b;
    return;
  }
  at = ~at;
  if (r->count == r->cap) {
    int cap = r->cap ? r->cap * 2 : 4;
    r->index = check(realloc(r->index, (size_t)cap * sizeof *r->index));
    r->cap = cap;
  }
  memmove(&r->index[at + 1], &r->index[at],
          (size_t)(r->count - at) * sizeof *r->index);
  r->index[at].path = check(strdup(path));
  r->index[at].content = b;
  r->count++;
}
static bool rm(repo *r, const char *path) {
  int at = find(r->index, r->count, path);
  if (at < 0)
    return false;
  free(r->index[at].path);
  r->count--;
  memmove(&r->index[at], &r->index[at + 1],
          (size_t)(r->count - at) * sizeof *r->index);
  return true;
}

static entry *entries_copy(const entry *from, int n) {
  entry *to = check(calloc((size_t)n + 1, sizeof *to));
  for (int i = 0; i < n; i++) {
    to[i].path = check(strdup(from[i].path));
    to[i].content = from[i].content;
  }
  return to;
}
static void entries_free(entry *e, int n) {
  for (int i = 0; i < n; i++)
    free(e[i].path);
  free(e);
}

static commit *commit_new(repo *r, const char *message, commit *a, commit *b) {
  commit *c = check(calloc(1, sizeof *c));
  c->id = ++r->next_id;
  c->message = check(strdup(message));
  c->entries = entries_copy(r->index, r->count);
  c->count = r->count;
  c->parents[0] = a;
  c->parents[1] = b;
  c->older = r->commits;
  r->commits = c;
  return c;
}
static commit *record(repo *r, const char *message) {
  commit *c = commit_new(r, message, r->head->tip, NULL);
  r->head->tip = c;
  return c;
}

static branch *branch_find(repo *r, const char *name) {
  for (branch *b = r->branches; b; b = b->next)
    if (strcmp(b->name, name) == 0)
      return b;
  return NULL;
}
static branch *branch_new(repo *r, const char *name) {
  if (branch_find(r, name))
    return NULL;
  branch *b = check(calloc(1, sizeof *b));
  b->name = check(strdup(name));
  b->tip = r->head ? r->head->tip : NULL;
  b->next = r->branches;
  r->branches = b;
  return b;
}
static bool branch_delete(repo *r, const char *name) {
  for (branch **at = &r->branches; *at; at = &(*at)->next) {
    branch *b = *at;
    if (strcmp(b->name, name) != 0)
      continue;
    if (b == r->head)
      return false;
    *at = b->next;
    free(b->name);
    free(b);
    return true;
  }
  return false;
}
static void load(repo *r, const commit *c) {
  entries_free(r->index, r->count);
  r->index = c ? entries_copy(c->entries, c->count) : NULL;
  r->count = c ? c->count : 0;
  r->cap = c ? c->count + 1 : 0;
}
static bool checkout(repo *r, const char *name) {
  branch *b = branch_find(r, name);
  if (!b)
    return false;
  r->head = b;
  load(r, b->tip);
  return true;
}

static void mark(commit *c, int with) {
  while (c && c->mark != with) {
    c->mark = with;
    mark(c->parents[1], with);
    c = c->parents[0];
  }
}
static commit *merge_base(repo *r, commit *a, commit *b) {
  int ofa = ++r->mark;
  mark(a, ofa);
  commit **queue = check(malloc((size_t)(r->next_id + 1) * 2 * sizeof *queue));
  int head = 0, tail = 0;
  int seen = ++r->mark;
  commit *best = NULL;
  queue[tail++] = b;
  while (head < tail && !best) {
    commit *c = queue[head++];
    if (!c || c->mark == seen)
      continue;
    if (c->mark == ofa)
      best = c;
    c->mark = seen;
    for (int i = 0; i < 2 && tail < (r->next_id + 1) * 2; i++)
      queue[tail++] = c->parents[i];
  }
  free(queue);
  return best;
}

static const blob *content(const commit *c, const char *path) {
  int at = c ? find(c->entries, c->count, path) : -1;
  return at < 0 ? NULL : c->entries[at].content;
}
static int merge(repo *r, const char *name) {
  branch *other = branch_find(r, name);
  if (!other || !other->tip || !r->head->tip)
    return -1;
  commit *ours = r->head->tip, *theirs = other->tip;
  commit *base = merge_base(r, ours, theirs);
  if (base == theirs)
    return 0;
  int conflicts = 0;
  for (int i = 0; i < theirs->count; i++) {
    const char *path = theirs->entries[i].path;
    const blob *t = theirs->entries[i].content, *o = content(ours, path),
               *b = content(base, path);
    if (t == o || t == b)
      continue;
    if (o == b) {
      add(r, path, t->data);
      continue;
    }
    size_t n = strlen(o ? o->data : "") + strlen(t->data) + 32;
    char *both = check(malloc(n));
    snprintf(both, n, "<<<%s===%s>>>", o ? o->data : "", t->data);
    add(r, path, both);
    free(both);
    conflicts++;
  }
  for (int i = 0; base && i < base->count; i++) {
    const char *path = base->entries[i].path;
    if (!content(theirs, path) &&
        content(ours, path) == base->entries[i].content)
      rm(r, path);
  }
  char message[64];
  snprintf(message, sizeof message, "merge %s", name);
  r->head->tip = commit_new(r, message, ours, theirs);
  return conflicts;
}

static int collect(repo *r) {
  int live = ++r->mark, gone = 0;
  for (branch *b = r->branches; b; b = b->next)
    mark(b->tip, live);
  for (commit **at = &r->commits; *at;) {
    commit *c = *at;
    if (c->mark == live) {
      at = &c->older;
      continue;
    }
    *at = c->older;
    entries_free(c->entries, c->count);
    free(c->message);
    free(c);
    gone++;
  }
  return gone;
}

static void status(const repo *r) {
  printf("on %s:", r->head->name);
  for (int i = 0; i < r->count; i++)
    printf(" %s=%s", r->index[i].path, r->index[i].content->data);
  printf("\n");
}
static void show_log(const repo *r) {
  for (const commit *c = r->head->tip; c; c = c->parents[0])
    printf("  %d %s%s\n", c->id, c->message, c->parents[1] ? " (merge)" : "");
}

static void repo_free(repo *r) {
  for (int i = 0; i < 32; i++)
    while (r->blobs[i]) {
      blob *b = r->blobs[i];
      r->blobs[i] = b->chain;
      free(b->data);
      free(b);
    }
  while (r->branches) {
    branch *b = r->branches;
    r->branches = b->next;
    free(b->name);
    free(b);
  }
  r->head = NULL;
  collect(r);
  entries_free(r->index, r->count);
  assert(!r->commits);
  *r = (repo){0};
}

int main(void) {
  repo r = {0};
  r.head = branch_new(&r, "main");
  add(&r, "readme", "hello");
  add(&r, "main.c", "int main;");
  add(&r, "a", "1");
  record(&r, "start");
  branch_new(&r, "topic");
  checkout(&r, "topic");
  add(&r, "a", "2");
  add(&r, "new", "file");
  rm(&r, "readme");
  record(&r, "topic work");
  add(&r, "main.c", "int main(void);");
  record(&r, "more");
  status(&r);
  checkout(&r, "main");
  add(&r, "a", "3");
  add(&r, "zeta", "hello");
  record(&r, "main work");
  printf("conflicts %d\n", merge(&r, "topic"));
  status(&r);
  show_log(&r);
  printf("again %d, none %d\n", merge(&r, "topic"), merge(&r, "nothing"));
  branch_new(&r, "dead");
  checkout(&r, "dead");
  add(&r, "x", "y");
  record(&r, "lost");
  record(&r, "lost too");
  printf("delete head %d\n", branch_delete(&r, "dead"));
  checkout(&r, "main");
  printf("delete %d, collect", branch_delete(&r, "dead"));
  printf(" %d, blobs %d\n", collect(&r), r.nblobs);
  repo_free(&r);
  return 0;
}
