#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "archive.h"

struct totals {
  size_t size;
  size_t packed;
};

static int list_member(const archive_stat *st, void *user) {
  struct totals *t = user;
  printf("%-12s %-5s %6zu %6zu %08x\n", st->name, st->method, st->size, st->packed, st->crc);
  t->size += st->size;
  t->packed += st->packed;
  return 0;
}

static int find_large(const archive_stat *st, void *user) {
  const size_t *limit = user;
  return st->size > *limit;
}

static void show(const archive *a, const char *name) {
  char *data = NULL;
  size_t length = 0;
  archive_error err = archive_extract(a, name, &data, &length);
  if (err != ARCHIVE_OK) {
    printf("%s: %s\n", name, archive_strerror(err));
    return;
  }
  printf("%s: %zu bytes: %.40s\n", name, length, data);
  free(data);
}

static archive_error build(uint8_t **bytes, size_t *length) {
  static const char lyric[] = "row row row your boat, gently down the stream, row row row your boat";
  char zeros[600];
  uint8_t noise[64];
  archive_error err;
  archive_writer *w = archive_create();
  if (w == NULL)
    return ARCHIVE_NO_MEMORY;

  memset(zeros, 'z', sizeof(zeros));
  for (size_t i = 0; i < sizeof(noise); i++)
    noise[i] = (uint8_t)(i * 37 + (i >> 2));
  if ((err = archive_add(w, "lyric.txt", lyric, strlen(lyric))) != ARCHIVE_OK ||
      (err = archive_add(w, "zeros.bin", zeros, sizeof(zeros))) != ARCHIVE_OK ||
      (err = archive_add(w, "noise.bin", noise, sizeof(noise))) != ARCHIVE_OK ||
      (err = archive_add(w, "empty", "", 0)) != ARCHIVE_OK ||
      (err = archive_add(w, "a.txt", "hello", 5)) != ARCHIVE_OK) {
    archive_abandon(w);
    return err;
  }
  printf("again: %s\n", archive_strerror(archive_add(w, "a.txt", "x", 1)));
  return archive_finish(w, bytes, length);
}

int main(void) {
  uint8_t *bytes = NULL;
  size_t length = 0;
  archive *a = NULL;
  struct totals t = {0, 0};
  size_t limit = 500;

  archive_error err = build(&bytes, &length);
  if (err != ARCHIVE_OK) {
    fprintf(stderr, "build: %s\n", archive_strerror(err));
    return EXIT_FAILURE;
  }
  printf("%zu bytes\n", length);

  err = archive_open(&a, bytes, length);
  if (err != ARCHIVE_OK) {
    fprintf(stderr, "open: %s\n", archive_strerror(err));
    free(bytes);
    return EXIT_FAILURE;
  }
  archive_each(a, list_member, &t);
  printf("%zu members, %zu bytes in %zu, large: %d\n", archive_count(a), t.size, t.packed,
         archive_each(a, find_large, &limit));
  show(a, "lyric.txt");
  show(a, "a.txt");
  show(a, "empty");
  show(a, "zeros.bin");
  show(a, "missing");
  archive_close(a);

  /* Damage a member, then the directory, then cut the file. */
  bytes[6] ^= 0x20;
  if (archive_open(&a, bytes, length) == ARCHIVE_OK) {
    show(a, "lyric.txt");
    show(a, "a.txt");
    archive_close(a);
  }
  bytes[length - 7] = 0xFF;
  printf("damaged: %s\n", archive_strerror(archive_open(&a, bytes, length)));
  printf("cut: %s\n", archive_strerror(archive_open(&a, bytes, length / 2)));
  printf("short: %s\n", archive_strerror(archive_open(&a, bytes, 5)));
  free(bytes);
  return EXIT_SUCCESS;
}
