#include <stdlib.h>
#include <string.h>

#include "archive.h"
#include "codec.h"
#include "crc32.h"
#include "format.h"

struct archive {
  uint8_t *bytes;
  size_t length;
  entry *entries; /* sorted by name */
  size_t count;
};

static int by_name(const void *a, const void *b) {
  const entry *x = a, *y = b;
  return strcmp(x->name, y->name);
}

static int read_entry(reader *r, entry *e, size_t limit) {
  size_t n = reader_u16(r);
  const uint8_t *name = reader_bytes(r, n);
  if (name == NULL)
    return -1;
  e->name = malloc(n + 1);
  if (e->name == NULL)
    return -1;
  memcpy(e->name, name, n);
  e->name[n] = '\0';
  e->method = reader_u16(r);
  e->size = reader_u32(r);
  e->packed = reader_u32(r);
  e->crc = reader_u32(r);
  e->offset = reader_u32(r);
  if (r->bad || e->offset > limit || e->packed > limit - e->offset) {
    free(e->name);
    return -1;
  }
  return 0;
}

archive_error archive_open(archive **out, const uint8_t *bytes, size_t length) {
  archive_error err = ARCHIVE_BAD_FORMAT;
  archive *a;
  reader r;

  *out = NULL;
  if (length < 4 + ARCHIVE_TAIL || memcmp(bytes, ARCHIVE_MAGIC, 4) != 0)
    return ARCHIVE_BAD_FORMAT;
  a = calloc(1, sizeof(*a));
  if (a == NULL)
    return ARCHIVE_NO_MEMORY;
  a->bytes = malloc(length);
  if (a->bytes == NULL) {
    err = ARCHIVE_NO_MEMORY;
    goto fail;
  }
  memcpy(a->bytes, bytes, length);
  a->length = length;

  reader_init(&r, a->bytes + length - ARCHIVE_TAIL, ARCHIVE_TAIL);
  uint32_t directory = reader_u32(&r);
  uint32_t count = reader_u32(&r);
  if (directory > length - ARCHIVE_TAIL || count > length)
    goto fail;
  a->entries = calloc(count ? count : 1, sizeof(entry));
  if (a->entries == NULL) {
    err = ARCHIVE_NO_MEMORY;
    goto fail;
  }
  reader_init(&r, a->bytes + directory, length - ARCHIVE_TAIL - directory);
  while (a->count < count) {
    if (read_entry(&r, &a->entries[a->count], directory) != 0)
      goto fail;
    a->count++;
  }
  qsort(a->entries, a->count, sizeof(entry), by_name);
  *out = a;
  return ARCHIVE_OK;

fail:
  archive_close(a);
  return err;
}

void archive_close(archive *a) {
  if (!a)
    return;
  entries_free(a->entries, a->count);
  free(a->bytes);
  free(a);
}

size_t archive_count(const archive *a) { return a->count; }

int archive_each(const archive *a, archive_visitor visit, void *user) {
  for (size_t i = 0; i < a->count; i++) {
    const entry *e = &a->entries[i];
    const codec *c = codec_find(e->method);
    archive_stat st = {
        .name = e->name,
        .method = c ? c->name : "?",
        .size = e->size,
        .packed = e->packed,
        .crc = e->crc,
    };
    int stop = visit(&st, user);
    if (stop)
      return stop;
  }
  return 0;
}

archive_error archive_extract(const archive *a, const char *name, char **data, size_t *length) {
  entry key = {.name = (char *)name};
  const entry *e = bsearch(&key, a->entries, a->count, sizeof(entry), by_name);
  archive_error err;
  buffer out;

  if (e == NULL)
    return ARCHIVE_NOT_FOUND;
  const codec *c = codec_find(e->method);
  if (c == NULL)
    return ARCHIVE_BAD_FORMAT;
  buffer_init(&out);
  if (c->unpack(&out, a->bytes + e->offset, e->packed) != 0 || out.length != e->size) {
    err = ARCHIVE_BAD_FORMAT;
    goto fail;
  }
  if (crc32(0, out.data, out.length) != e->crc) {
    err = ARCHIVE_BAD_CHECKSUM;
    goto fail;
  }
  if (buffer_write(&out, "", 1) != 0) {
    err = ARCHIVE_NO_MEMORY;
    goto fail;
  }
  *data = (char *)out.data;
  *length = out.length - 1;
  return ARCHIVE_OK;
fail:
  buffer_free(&out);
  return err;
}
