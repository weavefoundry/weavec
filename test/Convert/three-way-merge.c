// A three-way merge of text files, with conflict markers.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct lines {
  char **items;
  int count;
  int capacity;
};

struct hunk {
  int base_from, base_to;
  int from, to;
};

struct hunks {
  struct hunk *items;
  int count;
};

static void *need(void *p) {
  if (p == NULL) {
    fputs("out of memory\n", stderr);
    exit(1);
  }
  return p;
}

static void lines_push(struct lines *l, const char *text, size_t length) {
  if (l->count == l->capacity) {
    int capacity = l->capacity == 0 ? 8 : l->capacity * 2;
    char **items = need(realloc(l->items, (size_t)capacity * sizeof *items));
    for (int i = l->capacity; i < capacity; i++)
      items[i] = NULL;
    l->items = items;
    l->capacity = capacity;
  }
  char *copy = need(malloc(length + 1));
  memcpy(copy, text, length);
  copy[length] = '\0';
  l->items[l->count++] = copy;
}

static struct lines lines_of(const char *text) {
  struct lines result = {0};
  while (*text != '\0') {
    const char *end = strchr(text, '\n');
    size_t length = end != NULL ? (size_t)(end - text) : strlen(text);
    lines_push(&result, text, length);
    text += length + (end != NULL ? 1 : 0);
  }
  return result;
}

static void lines_free(struct lines *l) {
  for (int i = 0; i < l->count; i++)
    free(l->items[i]);
  free(l->items);
  *l = (struct lines){0};
}

static struct hunks diff(const struct lines *a, const struct lines *b) {
  int n = a->count, m = b->count;
  int *table = need(calloc((size_t)(n + 1) * (size_t)(m + 1), sizeof *table));
#define AT(i, j) table[(i) * (m + 1) + (j)]
  for (int i = n - 1; i >= 0; i--)
    for (int j = m - 1; j >= 0; j--)
      AT(i, j) = strcmp(a->items[i], b->items[j]) == 0 ? AT(i + 1, j + 1) + 1
                 : AT(i + 1, j) > AT(i, j + 1)         ? AT(i + 1, j)
                                                       : AT(i, j + 1);
  struct hunks result = {0};
  int i = 0, j = 0;
  while (i < n || j < m) {
    if (i < n && j < m && strcmp(a->items[i], b->items[j]) == 0) {
      i++;
      j++;
      continue;
    }
    struct hunk h = {.base_from = i, .from = j};
    while (i < n || j < m) {
      if (i < n && j < m && strcmp(a->items[i], b->items[j]) == 0)
        break;
      if (j == m || (i < n && AT(i + 1, j) >= AT(i, j + 1)))
        i++;
      else
        j++;
    }
    h.base_to = i;
    h.to = j;
    result.items = need(realloc(result.items, (size_t)(result.count + 1) *
                                                  sizeof *result.items));
    result.items[result.count++] = h;
  }
#undef AT
  free(table);
  return result;
}

static void copy_range(struct lines *out, const struct lines *from, int first,
                       int last) {
  for (int i = first; i < last; i++)
    lines_push(out, from->items[i], strlen(from->items[i]));
}

static bool same_range(const struct lines *a, int a1, int a2,
                       const struct lines *b, int b1, int b2) {
  if (a2 - a1 != b2 - b1)
    return false;
  for (int i = 0; i < a2 - a1; i++)
    if (strcmp(a->items[a1 + i], b->items[b1 + i]) != 0)
      return false;
  return true;
}

struct side {
  const struct lines *text;
  struct hunks hunks;
  int next;
  int shift;
};

static bool side_touches(const struct side *s, int to) {
  return s->next < s->hunks.count && s->hunks.items[s->next].base_from <= to;
}

static void side_take(struct side *s, int *to) {
  const struct hunk *h = &s->hunks.items[s->next++];
  if (h->base_to > *to)
    *to = h->base_to;
  s->shift = h->to - h->base_to;
}

static int merge(struct lines *out, const struct lines *base,
                 const struct lines *ours, const struct lines *theirs) {
  struct side left = {.text = ours, .hunks = diff(base, ours)};
  struct side right = {.text = theirs, .hunks = diff(base, theirs)};
  int at = 0;
  int conflicts = 0;
  while (left.next < left.hunks.count || right.next < right.hunks.count) {
    int from = base->count + 1;
    if (left.next < left.hunks.count)
      from = left.hunks.items[left.next].base_from;
    if (right.next < right.hunks.count &&
        right.hunks.items[right.next].base_from < from)
      from = right.hunks.items[right.next].base_from;
    copy_range(out, base, at, from);
    int to = from;
    int left_first = from + left.shift, right_first = from + right.shift;
    bool by_left = false, by_right = false;
    for (;;) {
      if (side_touches(&left, to)) {
        side_take(&left, &to);
        by_left = true;
      } else if (side_touches(&right, to)) {
        side_take(&right, &to);
        by_right = true;
      } else {
        break;
      }
    }
    int left_last = to + left.shift, right_last = to + right.shift;
    if (!by_right || same_range(ours, left_first, left_last, theirs,
                                right_first, right_last)) {
      copy_range(out, ours, left_first, left_last);
    } else if (!by_left) {
      copy_range(out, theirs, right_first, right_last);
    } else {
      conflicts++;
      lines_push(out, "<<<<<<<", 7);
      copy_range(out, ours, left_first, left_last);
      lines_push(out, "=======", 7);
      copy_range(out, theirs, right_first, right_last);
      lines_push(out, ">>>>>>>", 7);
    }
    at = to;
  }
  copy_range(out, base, at, base->count);
  free(left.hunks.items);
  free(right.hunks.items);
  return conflicts;
}

static char *lines_join(const struct lines *l, const char *separator) {
  size_t length = 1;
  for (int i = 0; i < l->count; i++)
    length += strlen(l->items[i]) + strlen(separator);
  char *text = need(malloc(length));
  char *to = text;
  for (int i = 0; i < l->count; i++) {
    size_t n = strlen(l->items[i]);
    memcpy(to, l->items[i], n);
    to += n;
    n = strlen(separator);
    memcpy(to, separator, n);
    to += n;
  }
  *to = '\0';
  return text;
}

static void try_merge(const char *base, const char *ours, const char *theirs) {
  struct lines b = lines_of(base), o = lines_of(ours), t = lines_of(theirs);
  struct lines out = {0};
  int conflicts = merge(&out, &b, &o, &t);
  char *text = lines_join(&out, "|");
  printf("%d conflicts: %s\n", conflicts, text);
  free(text);
  lines_free(&out);
  lines_free(&b);
  lines_free(&o);
  lines_free(&t);
}

int main(void) {
  try_merge("a\nb\nc\nd\ne\n", "a\nb2\nc\nd\ne\n", "a\nb\nc\nd\ne\nf\n");
  try_merge("a\nb\nc\n", "a\nx\nc\n", "a\ny\nc\n");
  try_merge("a\nb\nc\n", "a\nx\nc\n", "a\nx\nc\n");
  try_merge("a\nb\nc\nd\n", "b\nc\nd\n", "a\nb\nd\n");
  try_merge("", "new\n", "");
  try_merge("a\nb\n", "", "a\nb\nc\n");
  try_merge("1\n2\n3\n4\n5\n6\n", "1\n2\ntwo\n3\n4\n5\n6\n",
            "1\n2\n3\n4\nfive\n6\n");
}
