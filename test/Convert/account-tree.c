// A binary search tree of intervals with a cache of recent queries (a ring),
// and a command reader over stdin-like text. (RFC 0043, amendment 281: the
// deletion of textbooks with sums that go up to the root.)
// RUN: %convert %s
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Booking {
  int from, to, max;
  char *who;
  struct Booking *left, *right, *parent;
} Booking;
typedef struct {
  Booking *root;
  int count;
  struct {
    int at;
    const Booking *found;
  } recent[4];
  int next;
} Calendar;
static int max2(int a, int b) { return a > b ? a : b; }
static void pull(Booking *b) {
  b->max = b->to;
  if (b->left)
    b->max = max2(b->max, b->left->max);
  if (b->right)
    b->max = max2(b->max, b->right->max);
}
static void forget(Calendar *c) {
  for (int i = 0; i < 4; i++) {
    c->recent[i].at = INT_MIN;
    c->recent[i].found = NULL;
  }
}
static const Booking *overlap(const Booking *b, int from, int to) {
  while (b) {
    if (b->from < to && from < b->to)
      return b;
    b = b->left && b->left->max > from ? b->left : b->right;
  }
  return NULL;
}
static bool book(Calendar *c, int from, int to, const char *who) {
  if (from >= to || overlap(c->root, from, to))
    return false;
  Booking *b = calloc(1, sizeof *b);
  if (!b)
    return false;
  b->from = from;
  b->to = b->max = to;
  b->who = strdup(who);
  if (!b->who) {
    free(b);
    return false;
  }
  Booking *parent = NULL, **at = &c->root;
  while (*at) {
    parent = *at;
    parent->max = max2(parent->max, to);
    at = from < parent->from ? &parent->left : &parent->right;
  }
  b->parent = parent;
  *at = b;
  c->count++;
  forget(c);
  return true;
}
static const Booking *at_time(Calendar *c, int t) {
  for (int i = 0; i < 4; i++)
    if (c->recent[i].at == t)
      return c->recent[i].found;
  const Booking *found = overlap(c->root, t, t + 1);
  c->recent[c->next].at = t;
  c->recent[c->next].found = found;
  c->next = (c->next + 1) % 4;
  return found;
}
static Booking *first(Booking *b) {
  while (b && b->left)
    b = b->left;
  return b;
}
static Booking *following(Booking *b) {
  if (b->right)
    return first(b->right);
  while (b->parent && b->parent->right == b)
    b = b->parent;
  return b->parent;
}
static void replace(Calendar *c, Booking *b, Booking *with) {
  if (!b->parent)
    c->root = with;
  else if (b->parent->left == b)
    b->parent->left = with;
  else
    b->parent->right = with;
  if (with)
    with->parent = b->parent;
}
static bool cancel(Calendar *c, int t) {
  Booking *b = c->root;
  while (b && !(b->from <= t && t < b->to))
    b = t < b->from ? b->left : b->right;
  if (!b)
    return false;
  forget(c);
  Booking *up = b->parent;
  if (!b->left)
    replace(c, b, b->right);
  else if (!b->right)
    replace(c, b, b->left);
  else {
    Booking *s = first(b->right);
    up = s->parent == b ? s : s->parent;
    if (s->parent != b) {
      replace(c, s, s->right);
      s->right = b->right;
      s->right->parent = s;
    }
    replace(c, b, s);
    s->left = b->left;
    s->left->parent = s;
  }
  for (; up; up = up->parent)
    pull(up);
  free(b->who);
  free(b);
  c->count--;
  return true;
}
static void bookings_free(Booking *b) {
  if (!b)
    return;
  bookings_free(b->left);
  bookings_free(b->right);
  free(b->who);
  free(b);
}
static void run(Calendar *c, char *line) {
  char *word = strtok(line, " ");
  if (!word)
    return;
  if (strcmp(word, "book") == 0) {
    char *from = strtok(NULL, " "), *to = strtok(NULL, " "),
         *who = strtok(NULL, "");
    if (!from || !to || !who) {
      puts("usage: book FROM TO WHO");
      return;
    }
    printf("book %s: %s\n", who,
           book(c, atoi(from), atoi(to), who) ? "ok" : "taken");
  } else if (strcmp(word, "who") == 0) {
    char *at = strtok(NULL, " ");
    const Booking *b = at ? at_time(c, atoi(at)) : NULL;
    printf("%s: %s\n", at ? at : "?", b ? b->who : "free");
  } else if (strcmp(word, "cancel") == 0) {
    char *at = strtok(NULL, " ");
    printf("cancel: %s\n", at && cancel(c, atoi(at)) ? "ok" : "nothing");
  } else if (strcmp(word, "list") == 0) {
    for (Booking *b = first(c->root); b; b = following(b))
      printf("[%d-%d %s max %d] ", b->from, b->to, b->who, b->max);
    printf("%d\n", c->count);
  } else
    printf("unknown: %s\n", word);
}
int main(void) {
  static const char script[] =
      "book 9 10 ann\nbook 10 12 bob\nbook 11 13 cleo\nbook 7 8 dan\nbook 14 "
      "18 eve\nbook 13 14 fay\nbook 20 21 gus\nlist\nwho 11\nwho 12\nwho "
      "11\ncancel 10\nwho 11\nlist\ncancel 9\ncancel 14\ncancel 3\nlist\nbook "
      "9\ndance\nwho\n";
  Calendar c = {0};
  forget(&c);
  char *text = strdup(script);
  if (!text)
    return 1;
  for (char *line = text, *end; *line; line = end + 1) {
    end = strchr(line, '\n');
    if (!end)
      break;
    *end = '\0';
    run(&c, line);
  }
  free(text);
  bookings_free(c.root);
}
