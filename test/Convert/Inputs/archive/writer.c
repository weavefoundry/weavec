#include <stdlib.h>
#include <string.h>

#include "archive.h"
#include "codec.h"
#include "crc32.h"
#include "format.h"

struct archive_writer {
  buffer out;
  entry *entries;
  size_t count;
  size_t capacity;
};

archive_writer *archive_create(void) {
  archive_writer *w = malloc(sizeof *w);
  if (w == NULL)
    return NULL;
  buffer_init(&w->out);
  w->entries = NULL;
  w->count = 0;
  w->capacity = 0;
  if (buffer_write(&w->out, ARCHIVE_MAGIC, 4) != 0) {
    free(w);
    return NULL;
  }
  return w;
}

void archive_abandon(archive_writer *w) {
  if (w == NULL)
    return;
  entries_free(w->entries, w->count);
  buffer_free(&w->out);
  free(w);
}

static entry *new_entry(archive_writer *w) {
  if (w->count == w->capacity) {
    size_t capacity = w->capacity ? 2 * w->capacity : 4;
    entry *entries = realloc(w->entries, capacity * sizeof(entry));
    if (entries == NULL)
      return NULL;
    w->entries = entries;
    w->capacity = capacity;
  }
  entry *e = &w->entries[w->count];
  memset(e, 0, sizeof(*e));
  return e;
}

archive_error archive_add(archive_writer *w, const char *name, const void *data, size_t length) {
  archive_error err = ARCHIVE_NO_MEMORY;
  buffer packed;

  for (size_t i = 0; i < w->count; i++)
    if (strcmp(w->entries[i].name, name) == 0)
      return ARCHIVE_EXISTS;

  buffer_init(&packed);
  entry *e = new_entry(w);
  if (e == NULL)
    goto out;
  const codec *c = codec_pack_best(&packed, data, length);
  if (c == NULL)
    goto out;
  e->name = strdup(name);
  if (e->name == NULL)
    goto out;
  e->method = c->method;
  e->size = (uint32_t)length;
  e->packed = (uint32_t)packed.length;
  e->crc = crc32(0, data, length);
  e->offset = (uint32_t)w->out.length;
  if (buffer_write(&w->out, packed.data, packed.length) != 0) {
    free(e->name);
    goto out;
  }
  w->count++;
  err = ARCHIVE_OK;
out:
  buffer_free(&packed);
  return err;
}

static int write_entry(buffer *out, const entry *e) {
  size_t n = strlen(e->name);
  return buffer_u16(out, (uint16_t)n) || buffer_write(out, e->name, n) ||
         buffer_u16(out, e->method) || buffer_u32(out, e->size) || buffer_u32(out, e->packed) ||
         buffer_u32(out, e->crc) || buffer_u32(out, e->offset);
}

archive_error archive_finish(archive_writer *w, uint8_t **bytes, size_t *length) {
  uint32_t directory = (uint32_t)w->out.length;
  for (size_t i = 0; i < w->count; i++)
    if (write_entry(&w->out, &w->entries[i]) != 0)
      goto fail;
  if (buffer_u32(&w->out, directory) != 0 || buffer_u32(&w->out, (uint32_t)w->count) != 0)
    goto fail;
  *bytes = w->out.data;
  *length = w->out.length;
  buffer_init(&w->out);
  archive_abandon(w);
  return ARCHIVE_OK;
fail:
  archive_abandon(w);
  return ARCHIVE_NO_MEMORY;
}
