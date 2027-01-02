// Linear scan over live ranges, with a list of the active ones.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct range {
  char name[8];
  int from, to;
  int reg, slot;
  struct range *next;
} range;
typedef struct {
  range *all;
  int count;
} program;
typedef struct {
  range *list;
  unsigned busy;
  int regs;
  int slots;
} state;

static range *range_of(program *p, const char *name) {
  for (range *r = p->all; r; r = r->next)
    if (!strcmp(r->name, name))
      return r;
  return NULL;
}
static void note(program *p, const char *name, int at) {
  range *r = range_of(p, name);
  if (r) {
    r->to = at;
    return;
  }
  r = calloc(1, sizeof *r);
  if (!r)
    abort();
  snprintf(r->name, sizeof r->name, "%s", name);
  r->from = r->to = at;
  r->reg = r->slot = -1;
  range **tail = &p->all;
  while (*tail)
    tail = &(*tail)->next;
  *tail = r;
  p->count++;
}
static void scan(program *p, const char *text) {
  int line = 0;
  for (const char *s = text; *s; line++) {
    while (*s && *s != '\n') {
      if (*s >= 'a' && *s <= 'z') {
        char name[8];
        size_t n = 0;
        while ((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9')) {
          if (n + 1 < sizeof name)
            name[n++] = *s;
          s++;
        }
        name[n] = '\0';
        note(p, name, line);
      } else {
        s++;
      }
    }
    if (*s)
      s++;
  }
}
struct active {
  range *who;
  struct active *next;
};
static void insert_active(struct active **at, range *r) {
  struct active *a = malloc(sizeof *a);
  if (!a)
    abort();
  a->who = r;
  while (*at && (*at)->who->to <= r->to)
    at = &(*at)->next;
  a->next = *at;
  *at = a;
}
static void expire(struct active **at, unsigned *busy, int now) {
  while (*at && (*at)->who->to < now) {
    struct active *gone = *at;
    *at = gone->next;
    *busy &= ~(1u << gone->who->reg);
    free(gone);
  }
}
static range *take_last(struct active **at) {
  if (!*at)
    return NULL;
  while ((*at)->next)
    at = &(*at)->next;
  range *r = (*at)->who;
  free(*at);
  *at = NULL;
  return r;
}
static int allocate(program *p, int regs) {
  struct active *active = NULL;
  unsigned busy = 0;
  int slots = 0;
  for (range *r = p->all; r; r = r->next) {
    expire(&active, &busy, r->from);
    int reg = 0;
    while (reg < regs && busy & (1u << reg))
      reg++;
    if (reg < regs) {
      r->reg = reg;
      busy |= 1u << reg;
      insert_active(&active, r);
      continue;
    }
    range *last = take_last(&active);
    if (last && last->to > r->to) {
      r->reg = last->reg;
      last->reg = -1;
      last->slot = slots++;
      insert_active(&active, r);
    } else {
      r->slot = slots++;
      if (last)
        insert_active(&active, last);
    }
  }
  while (active) {
    struct active *next = active->next;
    free(active);
    active = next;
  }
  return slots;
}
static void show(const program *p) {
  for (const range *r = p->all; r; r = r->next) {
    printf("%-4s [%d, %d] ", r->name, r->from, r->to);
    if (r->reg >= 0)
      printf("r%d\n", r->reg);
    else
      printf("slot %d\n", r->slot);
  }
}
static void clear(program *p) {
  range *r = p->all;
  while (r) {
    range *next = r->next;
    free(r);
    r = next;
  }
  p->all = NULL;
  p->count = 0;
}
int main(void) {
  const char *text = "a = 1\nb = a + 2\nc = a * b\nd = c - a\ne = b + d\nf = e "
                     "* e\ng = f + a\nout g c";
  for (int regs = 2; regs <= 4; regs++) {
    program p = {0};
    scan(&p, text);
    int slots = allocate(&p, regs);
    printf("%d registers: %d of %d spilled\n", regs, slots, p.count);
    show(&p);
    clear(&p);
  }
  return 0;
}
