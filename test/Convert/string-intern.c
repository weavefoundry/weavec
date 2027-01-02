// A table that keeps one copy of each string, in an arena.
// RUN: %convert --guarded arena_alloc %s
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHUNK 4096
struct chunk { struct chunk *next; size_t used; char data[]; };
struct arena { struct chunk *chunks; size_t total; };
struct symbol { const char *text; uint32_t hash; uint32_t length; };
struct interner { struct arena arena; struct symbol **table; size_t capacity, count; };

static void *arena_alloc(struct arena *a, size_t size) {
  size = (size + 7) & ~(size_t)7;
  if (!a->chunks || a->chunks->used + size > CHUNK) {
    struct chunk *c = malloc(sizeof *c + (size > CHUNK ? size : CHUNK));
    if (!c) { perror("malloc"); exit(1); }
    c->used = 0;
    c->next = a->chunks;
    a->chunks = c;
  }
  void *p = a->chunks->data + a->chunks->used;
  a->chunks->used += size;
  a->total += size;
  return p;
}
static void arena_free(struct arena *a) {
  struct chunk *c = a->chunks;
  while (c) { struct chunk *next = c->next; free(c); c = next; }
  a->chunks = NULL;
  a->total = 0;
}
static uint32_t fnv(const char *s, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
  return h;
}
static void grow(struct interner *in) {
  size_t cap = in->capacity ? in->capacity * 2 : 8;
  struct symbol **table = calloc(cap, sizeof *table);
  if (!table) exit(1);
  for (size_t i = 0; i < in->capacity; i++) {
    struct symbol *s = in->table[i];
    if (!s) continue;
    size_t j = s->hash & (cap - 1);
    while (table[j]) j = (j + 1) & (cap - 1);
    table[j] = s;
  }
  free(in->table);
  in->table = table;
  in->capacity = cap;
}
static const struct symbol *intern(struct interner *in, const char *s, size_t n) {
  if (in->count * 4 >= in->capacity * 3) grow(in);
  uint32_t h = fnv(s, n);
  size_t i = h & (in->capacity - 1);
  for (; in->table[i]; i = (i + 1) & (in->capacity - 1)) {
    struct symbol *have = in->table[i];
    if (have->hash == h && have->length == n && memcmp(have->text, s, n) == 0) return have;
  }
  char *text = arena_alloc(&in->arena, n + 1);
  memcpy(text, s, n);
  text[n] = '\0';
  struct symbol *sym = arena_alloc(&in->arena, sizeof *sym);
  sym->text = text;
  sym->hash = h;
  sym->length = (uint32_t)n;
  in->table[i] = sym;
  in->count++;
  return sym;
}
int main(void) {
  struct interner in = {0};
  const char *text = "the quick brown fox jumps over the lazy dog and the quick cat";
  const struct symbol *first = NULL;
  size_t same = 0;
  for (const char *p = text; *p;) {
    size_t n = strcspn(p, " ");
    const struct symbol *s = intern(&in, p, n);
    if (!first) first = s;
    else if (s == first) same++;
    p += n;
    p += strspn(p, " ");
  }
  printf("%zu symbols, '%s' again %zu times, %zu bytes\n", in.count, first->text, same, in.arena.total);
  free(in.table);
  arena_free(&in.arena);
  return 0;
}
