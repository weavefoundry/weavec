#include "match.h"

#include <stdlib.h>
#include <string.h>

/* The captures of a thread, shared by the threads that split from it. */
struct saves {
  int refs;
  int slot[];
};

struct thread {
  int pc;
  struct saves *saves;
};

struct list {
  struct thread *threads;
  int count;
  int *mark; /* for each instruction, the step that added it */
};

struct matcher {
  const struct program *prog;
  const char *text;
  size_t length;
  struct list lists[2];
  int failed;
};

static struct saves *saves_new(int slots) {
  struct saves *s = malloc(sizeof(*s) + (size_t)slots * sizeof(int));
  if (!s)
    return NULL;
  s->refs = 1;
  for (int i = 0; i < slots; i++)
    s->slot[i] = -1;
  return s;
}

static struct saves *saves_copy(const struct saves *from, int slots) {
  struct saves *s = saves_new(slots);
  if (s)
    memcpy(s->slot, from->slot, (size_t)slots * sizeof(int));
  return s;
}

static void add_thread(struct matcher *m, struct list *l, int pc, const struct saves *saves,
                       size_t at) {
  if (m->failed || l->mark[pc] == (int)at)
    return;
  l->mark[pc] = (int)at;
  const struct inst *i = &m->prog->code[pc];
  switch (i->op) {
  case OP_JMP:
    add_thread(m, l, i->x, saves, at);
    break;
  case OP_SPLIT:
    add_thread(m, l, i->x, saves, at);
    add_thread(m, l, i->y, saves, at);
    break;
  case OP_BOL:
    if (at == 0)
      add_thread(m, l, pc + 1, saves, at);
    break;
  case OP_EOL:
    if (at == m->length)
      add_thread(m, l, pc + 1, saves, at);
    break;
  case OP_SAVE: {
    struct saves *changed = saves_copy(saves, m->prog->slots);
    if (!changed) {
      m->failed = 1;
      return;
    }
    changed->slot[i->x] = (int)at;
    add_thread(m, l, pc + 1, changed, at);
    free(changed);
    break;
  }
  default: {
    struct thread *t = &l->threads[l->count];
    t->saves = saves_copy(saves, m->prog->slots);
    if (!t->saves) {
      m->failed = 1;
      return;
    }
    t->pc = pc;
    l->count++;
  }
  }
}

static void clear_list(struct list *l) {
  for (int i = 0; i < l->count; i++)
    free(l->threads[i].saves);
  l->count = 0;
}

static int init_list(struct list *l, int size) {
  l->threads = calloc((size_t)size, sizeof(*l->threads));
  l->mark = malloc((size_t)size * sizeof(*l->mark));
  l->count = 0;
  if (!l->threads || !l->mark)
    return -1;
  for (int i = 0; i < size; i++)
    l->mark[i] = -1;
  return 0;
}

static void free_list(struct list *l) {
  clear_list(l);
  free(l->threads);
  free(l->mark);
}

static int accepts(const struct matcher *m, const struct inst *i, size_t at) {
  if (at >= m->length)
    return 0;
  unsigned char c = (unsigned char)m->text[at];
  switch (i->op) {
  case OP_CHAR:
    return c == i->x;
  case OP_ANY:
    return c != '\n';
  case OP_CLASS:
    return charset_has(&m->prog->sets[i->x], c);
  default:
    return 0;
  }
}

int nfa_search(const struct program *prog, const char *text, int **captures) {
  struct matcher m;
  struct saves *best = NULL;
  struct saves *none;
  int found = -1;

  memset(&m, 0, sizeof(m));
  m.prog = prog;
  m.text = text;
  m.length = strlen(text);
  *captures = NULL;
  none = saves_new(prog->slots);
  if (!none)
    return -1;
  if (init_list(&m.lists[0], prog->length) < 0 || init_list(&m.lists[1], prog->length) < 0)
    goto done;

  for (size_t at = 0; at <= m.length && !m.failed; at++) {
    struct list *now = &m.lists[at % 2];
    struct list *next = &m.lists[(at + 1) % 2];
    if (!best) {
      none->slot[0] = (int)at;
      add_thread(&m, now, 0, none, at);
    }
    if (now->count == 0 && best)
      break;
    for (int k = 0; k < now->count; k++) {
      struct thread *t = &now->threads[k];
      const struct inst *i = &prog->code[t->pc];
      if (i->op == OP_MATCH) {
        free(best);
        best = t->saves;
        t->saves = NULL;
        best->slot[1] = (int)at;
        break; /* the threads after it have a lower priority */
      }
      if (accepts(&m, i, at))
        add_thread(&m, next, t->pc + 1, t->saves, at + 1);
    }
    clear_list(now);
  }
  if (m.failed)
    goto done;
  found = 0;
  if (best) {
    int *copy = malloc((size_t)prog->slots * sizeof(int));
    if (!copy) {
      found = -1;
      goto done;
    }
    memcpy(copy, best->slot, (size_t)prog->slots * sizeof(int));
    *captures = copy;
    found = 1;
  }

done:
  free(best);
  free(none);
  free_list(&m.lists[0]);
  free_list(&m.lists[1]);
  return found;
}
