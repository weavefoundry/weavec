// An archive of log files that leaves each function through its labels when
// something fails.
// RUN: %convert %s
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct buffer {
  unsigned char *bytes;
  size_t len, cap;
} buffer;
typedef struct member {
  char *name;
  uint32_t sum;
  size_t size;
  struct member *next;
} member;
typedef struct archive {
  FILE *file;
  member *members;
  member **last;
  size_t written;
} archive;

static int buffer_add(buffer *b, const void *from, size_t n) {
  if (b->cap - b->len < n) {
    size_t cap = b->cap ? b->cap : 64;
    while (cap - b->len < n)
      cap *= 2;
    unsigned char *bytes = realloc(b->bytes, cap);
    if (!bytes)
      return -ENOMEM;
    b->bytes = bytes;
    b->cap = cap;
  }
  memcpy(b->bytes + b->len, from, n);
  b->len += n;
  return 0;
}
static uint32_t checksum(const unsigned char *p, size_t n) {
  uint32_t a = 1, b = 0;
  for (size_t i = 0; i < n; i++) {
    a = (a + p[i]) % 65521;
    b = (b + a) % 65521;
  }
  return b << 16 | a;
}
static int slurp(FILE *f, buffer *out) {
  unsigned char chunk[32];
  size_t n;
  int rc = 0;
  while ((n = fread(chunk, 1, sizeof chunk, f)) > 0)
    if ((rc = buffer_add(out, chunk, n)) != 0)
      return rc;
  return ferror(f) ? -EIO : 0;
}
static int archive_open(archive **out) {
  int rc = 0;
  archive *a = calloc(1, sizeof *a);
  if (!a)
    return -ENOMEM;
  a->last = &a->members;
  a->file = tmpfile();
  if (!a->file) {
    rc = -errno;
    goto fail;
  }
  if (fputs("ARC1", a->file) < 0) {
    rc = -EIO;
    goto fail_file;
  }
  a->written = 4;
  *out = a;
  return 0;
fail_file:
  fclose(a->file);
fail:
  free(a);
  return rc;
}
static int archive_add(archive *a, const char *name, FILE *from) {
  int rc;
  buffer data = {0};
  member *m = NULL;
  if ((rc = slurp(from, &data)) != 0)
    goto out;
  m = calloc(1, sizeof *m);
  if (!m) {
    rc = -ENOMEM;
    goto out;
  }
  m->name = strdup(name);
  if (!m->name) {
    rc = -ENOMEM;
    goto out;
  }
  for (const member *k = a->members; k; k = k->next)
    if (strcmp(k->name, name) == 0) {
      rc = -EEXIST;
      goto out;
    }
  m->size = data.len;
  m->sum = checksum(data.bytes, data.len);
  if (data.len && fwrite(data.bytes, 1, data.len, a->file) != data.len) {
    rc = -EIO;
    goto out;
  }
  a->written += data.len;
  *a->last = m;
  a->last = &m->next;
  m = NULL;
out:
  if (m) {
    free(m->name);
    free(m);
  }
  free(data.bytes);
  return rc;
}
static int archive_check(archive *a, int *bad) {
  int rc = 0;
  unsigned char *bytes = NULL;
  *bad = 0;
  if (fseek(a->file, 4, SEEK_SET) != 0)
    return -errno;
  for (const member *m = a->members; m; m = m->next) {
    unsigned char *more = realloc(bytes, m->size ? m->size : 1);
    if (!more) {
      rc = -ENOMEM;
      goto done;
    }
    bytes = more;
    if (fread(bytes, 1, m->size, a->file) != m->size) {
      rc = -EIO;
      goto done;
    }
    if (checksum(bytes, m->size) != m->sum)
      ++*bad;
  }
done:
  free(bytes);
  return rc;
}
static void archive_close(archive *a) {
  if (!a)
    return;
  while (a->members) {
    member *m = a->members;
    a->members = m->next;
    free(m->name);
    free(m);
  }
  if (a->file)
    fclose(a->file);
  free(a);
}
static int add_text(archive *a, const char *name, const char *text) {
  int rc = -EIO;
  FILE *f = tmpfile();
  if (!f)
    return -errno;
  if (fputs(text, f) < 0 || fflush(f) != 0)
    goto out;
  rewind(f);
  rc = archive_add(a, name, f);
out:
  fclose(f);
  return rc;
}

int main(void) {
  archive *a = NULL;
  int rc = archive_open(&a), bad = 0;
  if (rc) {
    fprintf(stderr, "open: %s\n", strerror(-rc));
    return 1;
  }
  char big[500];
  memset(big, 'x', sizeof big - 1);
  big[sizeof big - 1] = '\0';
  static const char *const names[] = {"a.log", "b.log", "a.log", "big.log",
                                      "none.log"};
  const char *const texts[] = {"first\n", "second line\n", "again", big, ""};
  for (int i = 0; i < 5; i++) {
    rc = add_text(a, names[i], texts[i]);
    printf("%s: %s\n", names[i],
           rc == -EEXIST ? "exists"
           : rc          ? strerror(-rc)
                         : "added");
  }
  rc = archive_check(a, &bad);
  printf("check %d, %d bad, %zu bytes\n", rc, bad, a->written);
  if (fseek(a->file, 6, SEEK_SET) == 0)
    fputc('?', a->file);
  rc = archive_check(a, &bad);
  printf("check %d, %d bad\n", rc, bad);
  for (const member *m = a->members; m; m = m->next)
    printf("%08x %4zu %s\n", m->sum, m->size, m->name);
  archive_close(a);
  return 0;
}
