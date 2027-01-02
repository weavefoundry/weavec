#ifndef ARCHIVE_H
#define ARCHIVE_H

#include <stddef.h>
#include <stdint.h>

#include "buffer.h"

typedef enum {
  ARCHIVE_OK,
  ARCHIVE_NO_MEMORY,
  ARCHIVE_BAD_FORMAT,
  ARCHIVE_BAD_CHECKSUM,
  ARCHIVE_NOT_FOUND,
  ARCHIVE_EXISTS
} archive_error;

const char *archive_strerror(archive_error err);

/* Writing */
typedef struct archive_writer archive_writer;

archive_writer *archive_create(void);
void archive_abandon(archive_writer *w);
archive_error archive_add(archive_writer *w, const char *name, const void *data, size_t length);
/* Ends the archive, frees the writer and gives the bytes to the caller. */
archive_error archive_finish(archive_writer *w, uint8_t **bytes, size_t *length);

/* Reading */
typedef struct archive archive;

typedef struct {
  const char *name;
  const char *method;
  size_t size;
  size_t packed;
  uint32_t crc;
} archive_stat;

typedef int (*archive_visitor)(const archive_stat *st, void *user);

/* The archive keeps a copy of the bytes. */
archive_error archive_open(archive **out, const uint8_t *bytes, size_t length);
void archive_close(archive *a);
size_t archive_count(const archive *a);
int archive_each(const archive *a, archive_visitor visit, void *user);
/* The caller frees *data, which ends in a zero that *length does not count. */
archive_error archive_extract(const archive *a, const char *name, char **data, size_t *length);

#endif
