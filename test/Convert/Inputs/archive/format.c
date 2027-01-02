#include "format.h"

#include <stdlib.h>

#include "archive.h"

void entries_free(entry *entries, size_t count) {
  for (size_t i = 0; i < count; i++)
    free(entries[i].name);
  free(entries);
}

const char *archive_strerror(archive_error err) {
  static const char *const messages[] = {
      [ARCHIVE_OK] = "ok",
      [ARCHIVE_NO_MEMORY] = "out of memory",
      [ARCHIVE_BAD_FORMAT] = "not an archive",
      [ARCHIVE_BAD_CHECKSUM] = "bad checksum",
      [ARCHIVE_NOT_FOUND] = "no such member",
      [ARCHIVE_EXISTS] = "member exists",
  };
  if ((size_t)err >= sizeof(messages) / sizeof(messages[0]))
    return "unknown error";
  return messages[err];
}
