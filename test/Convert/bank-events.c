// An event-sourced bank: parse commands from text, keep per-account
// histories, undo by compensation, print statements.
// RUN: %convert %s
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
enum kind { OPEN, DEPOSIT, WITHDRAW, TRANSFER, UNDO };
struct event {
  enum kind kind;
  int id;
  char *from, *to;
  long amount;
  bool undone;
  struct event *next;
};
struct account {
  char *owner;
  long balance;
  struct event **history;
  size_t used, size;
  struct account *next;
};
struct bank {
  struct event *first, *last;
  struct account *accounts;
  int next_id;
  char error[80];
};
static bool fail(struct bank *b, const char *format, ...) {
  va_list args;
  va_start(args, format);
  vsnprintf(b->error, sizeof b->error, format, args);
  va_end(args);
  return false;
}
static struct account *find(struct bank *b, const char *owner) {
  for (struct account *a = b->accounts; a; a = a->next)
    if (strcmp(a->owner, owner) == 0)
      return a;
  return NULL;
}
static void remember(struct account *a, struct event *e) {
  if (a->used == a->size) {
    size_t size = a->size ? a->size * 2 : 4;
    struct event **h = realloc(a->history, size * sizeof *h);
    if (!h)
      abort();
    a->history = h;
    a->size = size;
  }
  a->history[a->used++] = e;
}
static bool move(struct bank *b, struct event *e, int sign) {
  struct account *from = e->from ? find(b, e->from) : NULL;
  struct account *to = e->to ? find(b, e->to) : NULL;
  if ((e->from && !from) || (e->to && !to))
    return fail(b, "no account '%s'", from ? e->to : e->from);
  if (sign < 0) {
    struct account *t = from;
    from = to;
    to = t;
  }
  if (from && from->balance < e->amount)
    return fail(b, "%s has only %ld", from->owner, from->balance);
  if (from)
    from->balance -= e->amount;
  if (to)
    to->balance += e->amount;
  if (sign > 0) {
    if (from)
      remember(from, e);
    if (to)
      remember(to, e);
  }
  return true;
}
static struct event *event_new(enum kind kind, const char *from, const char *to,
                               long amount) {
  struct event *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->kind = kind;
  e->from = from ? strdup(from) : NULL;
  e->to = to ? strdup(to) : NULL;
  e->amount = amount;
  return e;
}
static void event_free(struct event *e) {
  if (!e)
    return;
  free(e->from);
  free(e->to);
  free(e);
}
static bool apply(struct bank *b, struct event *e) {
  switch (e->kind) {
  case OPEN: {
    if (find(b, e->to))
      return fail(b, "'%s' is open", e->to);
    struct account *a = calloc(1, sizeof *a);
    if (!a)
      abort();
    a->owner = strdup(e->to);
    a->balance = e->amount;
    a->next = b->accounts;
    b->accounts = a;
    remember(a, e);
    return true;
  }
  case UNDO:
    for (struct event *p = b->first; p; p = p->next)
      if (p->id == e->amount) {
        if (p->undone || p->kind == OPEN || p->kind == UNDO)
          return fail(b, "cannot undo %d", p->id);
        if (!move(b, p, -1))
          return false;
        p->undone = true;
        return true;
      }
    return fail(b, "no event %ld", e->amount);
  default:
    return move(b, e, 1);
  }
}
static bool submit(struct bank *b, struct event *e) {
  if (!apply(b, e)) {
    event_free(e);
    return false;
  }
  e->id = ++b->next_id;
  if (b->last)
    b->last->next = e;
  else
    b->first = e;
  b->last = e;
  return true;
}
static bool run(struct bank *b, const char *line) {
  char copy[128];
  snprintf(copy, sizeof copy, "%s", line);
  char *save = NULL, *argv[4] = {NULL};
  int argc = 0;
  for (char *w = strtok_r(copy, " ", &save); w && argc < 4;
       w = strtok_r(NULL, " ", &save))
    argv[argc++] = w;
  if (argc == 0)
    return true;
  if (!strcmp(argv[0], "open") && argc == 2)
    return submit(b, event_new(OPEN, NULL, argv[1], 0));
  if (!strcmp(argv[0], "deposit") && argc == 3)
    return submit(b, event_new(DEPOSIT, NULL, argv[1], atol(argv[2])));
  if (!strcmp(argv[0], "withdraw") && argc == 3)
    return submit(b, event_new(WITHDRAW, argv[1], NULL, atol(argv[2])));
  if (!strcmp(argv[0], "transfer") && argc == 4)
    return submit(b, event_new(TRANSFER, argv[1], argv[2], atol(argv[3])));
  if (!strcmp(argv[0], "undo") && argc == 2)
    return submit(b, event_new(UNDO, NULL, NULL, atol(argv[1])));
  return fail(b, "cannot read '%s'", line);
}
static void statement(const struct account *a) {
  printf("%s: %ld\n", a->owner, a->balance);
  for (size_t i = 0; i < a->used; i++) {
    const struct event *e = a->history[i];
    printf("  #%d %s%ld%s\n", e->id,
           e->from && !strcmp(e->from, a->owner) ? "-" : "+", e->amount,
           e->undone ? " (undone)" : "");
  }
}
static void bank_free(struct bank *b) {
  while (b->accounts) {
    struct account *a = b->accounts;
    b->accounts = a->next;
    free(a->owner);
    free(a->history);
    free(a);
  }
  for (struct event *e = b->first; e;) {
    struct event *next = e->next;
    event_free(e);
    e = next;
  }
}
int main(void) {
  static const char *const lines[] = {
      "open ann",          "open bob", "deposit ann 100", "transfer ann bob 30",
      "withdraw bob 50",   "undo 4",   "undo 4",          "open ann",
      "transfer bob cy 1", "hello",    "withdraw ann 100"};
  struct bank b = {0};
  for (size_t i = 0; i < sizeof lines / sizeof *lines; i++)
    if (!run(&b, lines[i]))
      printf("%s: %s\n", lines[i], b.error);
  for (const struct account *a = b.accounts; a; a = a->next)
    statement(a);
  bank_free(&b);
}
