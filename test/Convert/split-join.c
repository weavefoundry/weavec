// Strings split at a separator, joined and freed.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Splits `text` at `sep`; the result ends with NULL. */
char **split(const char *text, char sep, size_t *count) {
  size_t n = 1;
  for (const char *p = text; *p; p++)
    if (*p == sep)
      n++;
  char **parts = calloc(n + 1, sizeof(char *));
  if (!parts)
    return NULL;
  size_t i = 0;
  const char *start = text;
  for (const char *p = text;; p++) {
    if (*p == sep || *p == '\0') {
      size_t length = (size_t)(p - start);
      parts[i] = malloc(length + 1);
      if (!parts[i])
        goto fail;
      memcpy(parts[i], start, length);
      parts[i][length] = '\0';
      i++;
      start = p + 1;
      if (*p == '\0')
        break;
    }
  }
  *count = i;
  return parts;

fail:
  while (i > 0)
    free(parts[--i]);
  free(parts);
  return NULL;
}

void free_parts(char **parts) {
  if (!parts)
    return;
  for (char **p = parts; *p; p++)
    free(*p);
  free(parts);
}

char *join(char *const *parts, size_t count, const char *sep) {
  size_t total = 1;
  for (size_t i = 0; i < count; i++)
    total += strlen(parts[i]) + (i ? strlen(sep) : 0);
  char *out = malloc(total);
  if (!out)
    return NULL;
  char *p = out;
  for (size_t i = 0; i < count; i++) {
    if (i)
      p = stpcpy(p, sep);
    p = stpcpy(p, parts[i]);
  }
  *p = '\0';
  return out;
}

static int compare(const void *a, const void *b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}

int main(void) {
  size_t count = 0;
  char **parts = split("pear,apple,,fig,banana", ',', &count);
  if (!parts)
    return 1;
  qsort(parts, count, sizeof(char *), compare);
  char *joined = join(parts, count, " | ");
  if (joined)
    printf("%zu: %s\n", count, joined);
  free(joined);
  free_parts(parts);
  return 0;
}
