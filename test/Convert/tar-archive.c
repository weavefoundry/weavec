// A tar archive that is written and read in memory: headers of fixed size,
// a growing table of entries, and a filter that closes the gaps.
// RUN: %convert %s
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK 512

struct header {
  char name[100];
  char mode[8];
  char uid[8];
  char gid[8];
  char size[12];
  char mtime[12];
  char check[8];
  char type;
  char link[100];
  char rest[255];
};
_Static_assert(sizeof(struct header) == BLOCK, "a header is a block");

struct entry {
  char *name;
  unsigned char *data;
  size_t size;
  char type;
};
struct archive {
  struct entry *entries;
  size_t count, cap;
};
enum status { OK, TRUNCATED, BAD_CHECKSUM, BAD_NUMBER, NO_MEMORY };

static const char *status_text(enum status s) {
  switch (s) {
  case OK:
    return "ok";
  case TRUNCATED:
    return "truncated";
  case BAD_CHECKSUM:
    return "bad checksum";
  case BAD_NUMBER:
    return "bad number";
  case NO_MEMORY:
    return "no memory";
  }
  return "?";
}

static unsigned checksum(const struct header *h) {
  const unsigned char *bytes = (const unsigned char *)h;
  unsigned sum = 0;
  for (size_t i = 0; i < sizeof *h; i++) {
    size_t start = offsetof(struct header, check);
    sum += i >= start && i < start + sizeof h->check ? ' ' : bytes[i];
  }
  return sum;
}

static int octal(const char *field, size_t len, size_t *out) {
  size_t value = 0;
  size_t i = 0;
  while (i < len && field[i] == ' ')
    i++;
  for (; i < len && field[i] >= '0' && field[i] <= '7'; i++) {
    if (value > SIZE_MAX / 8)
      return 0;
    value = value * 8 + (size_t)(field[i] - '0');
  }
  *out = value;
  return i == len || field[i] == '\0' || field[i] == ' ';
}

static void entry_clear(struct entry *e) {
  free(e->name);
  free(e->data);
  e->name = NULL;
  e->data = NULL;
}
static void archive_free(struct archive *a) {
  for (size_t i = 0; i < a->count; i++)
    entry_clear(&a->entries[i]);
  free(a->entries);
  a->entries = NULL;
  a->count = a->cap = 0;
}

static enum status add(struct archive *a, const char *name, size_t name_len,
                       const void *data, size_t size, char type) {
  if (a->count == a->cap) {
    size_t cap = a->cap ? a->cap * 2 : 4;
    struct entry *entries = realloc(a->entries, cap * sizeof *entries);
    if (!entries)
      return NO_MEMORY;
    a->entries = entries;
    a->cap = cap;
  }
  struct entry e = {.size = size, .type = type};
  e.name = malloc(name_len + 1);
  e.data = malloc(size ? size : 1);
  if (!e.name || !e.data) {
    entry_clear(&e);
    return NO_MEMORY;
  }
  memcpy(e.name, name, name_len);
  e.name[name_len] = '\0';
  if (size)
    memcpy(e.data, data, size);
  a->entries[a->count++] = e;
  return OK;
}

static unsigned char *write_archive(const struct archive *a, size_t *size) {
  size_t total = 2 * BLOCK;
  for (size_t i = 0; i < a->count; i++)
    total += BLOCK + (a->entries[i].size + BLOCK - 1) / BLOCK * BLOCK;
  unsigned char *out = calloc(total, 1);
  if (!out)
    return NULL;
  size_t at = 0;
  for (size_t i = 0; i < a->count; i++) {
    const struct entry *e = &a->entries[i];
    struct header h = {0};
    snprintf(h.name, sizeof h.name, "%s", e->name);
    snprintf(h.mode, sizeof h.mode, "%07o", 0644u);
    snprintf(h.uid, sizeof h.uid, "%07o", 1000u);
    snprintf(h.gid, sizeof h.gid, "%07o", 1000u);
    snprintf(h.size, sizeof h.size, "%011zo", e->size);
    snprintf(h.mtime, sizeof h.mtime, "%011o", 0u);
    h.type = e->type;
    snprintf(h.check, sizeof h.check, "%06o", checksum(&h));
    memcpy(out + at, &h, sizeof h);
    at += BLOCK;
    if (e->size)
      memcpy(out + at, e->data, e->size);
    at += (e->size + BLOCK - 1) / BLOCK * BLOCK;
  }
  *size = total;
  return out;
}

static enum status read_archive(struct archive *a, const unsigned char *data,
                                size_t size) {
  size_t at = 0;
  while (at + BLOCK <= size) {
    struct header h;
    memcpy(&h, data + at, sizeof h);
    at += BLOCK;
    if (h.name[0] == '\0')
      return OK;
    size_t check, length;
    if (!octal(h.check, sizeof h.check, &check) ||
        !octal(h.size, sizeof h.size, &length))
      return BAD_NUMBER;
    if (check != checksum(&h))
      return BAD_CHECKSUM;
    if (length > size - at)
      return TRUNCATED;
    enum status s = add(a, h.name, strnlen(h.name, sizeof h.name), data + at,
                        length, h.type);
    if (s != OK)
      return s;
    at += (length + BLOCK - 1) / BLOCK * BLOCK;
  }
  return TRUNCATED;
}

static int by_name(const void *a, const void *b) {
  const struct entry *x = a, *y = b;
  return strcmp(x->name, y->name);
}

static size_t drop_matching(struct archive *a, const char *suffix) {
  size_t kept = 0, n = strlen(suffix);
  for (size_t i = 0; i < a->count; i++) {
    struct entry *e = &a->entries[i];
    size_t len = strlen(e->name);
    if (len >= n && strcmp(e->name + len - n, suffix) == 0) {
      entry_clear(e);
      continue;
    }
    if (kept != i) {
      a->entries[kept] = *e;
      *e = (struct entry){0};
    }
    kept++;
  }
  size_t dropped = a->count - kept;
  a->count = kept;
  return dropped;
}

int main(void) {
  struct archive a = {0};
  char big[1300];
  memset(big, 'x', sizeof big);
  add(&a, "notes.txt", 9, "remember the milk\n", 18, '0');
  add(&a, "src/main.c", 10, "int main(void) {}\n", 18, '0');
  add(&a, "big.bin", 7, big, sizeof big, '0');
  add(&a, "empty.txt", 9, NULL, 0, '0');
  size_t size = 0;
  unsigned char *bytes = write_archive(&a, &size);
  if (!bytes) {
    archive_free(&a);
    return 1;
  }
  printf("%zu bytes\n", size);
  struct archive b = {0};
  printf("%s\n", status_text(read_archive(&b, bytes, size)));
  qsort(b.entries, b.count, sizeof *b.entries, by_name);
  for (size_t i = 0; i < b.count; i++)
    printf("%s %zu %.10s\n", b.entries[i].name, b.entries[i].size,
           b.entries[i].size ? (const char *)b.entries[i].data : "-");
  printf("%zu dropped\n", drop_matching(&b, ".txt"));
  for (size_t i = 0; i < b.count; i++)
    printf("%s\n", b.entries[i].name);
  archive_free(&b);
  bytes[3] ^= 1;
  printf("%s\n", status_text(read_archive(&b, bytes, size)));
  bytes[3] ^= 1;
  printf("%s\n", status_text(read_archive(&b, bytes, 2000)));
  printf("%zu read\n", b.count);
  archive_free(&b);
  archive_free(&a);
  free(bytes);
  return 0;
}
