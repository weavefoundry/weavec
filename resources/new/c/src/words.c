#include "words.h"

#include <stdlib.h>
#include <string.h>

static int append(struct words *list, char *WEAVEC_OWNED word) {
  if (list->length == list->capacity) {
    size_t capacity = list->capacity ? 2 * list->capacity : 8;
    char **items = realloc(list->items, capacity * sizeof *items);
    if (!items) {
      free(word);
      return -1;
    }
    list->items = items;
    list->capacity = capacity;
  }
  list->items[list->length++] = word;
  return 0;
}

static int is_space(char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

int words_add(struct words *list, const char *WEAVEC_NULL_TERMINATED text) {
  size_t length = strlen(text);
  size_t start = 0;
  while (start < length) {
    size_t end = start;
    while (end < length && !is_space(text[end]))
      end++;
    if (end > start) {
      char *word = strndup(text + start, end - start);
      if (!word || append(list, word) != 0)
        return -1;
    }
    start = end + 1;
  }
  return 0;
}

size_t words_count(const struct words *list,
                   const char *WEAVEC_NULL_TERMINATED word) {
  size_t count = 0;
  for (size_t i = 0; i < list->length; i++)
    if (strcmp(list->items[i], word) == 0)
      count++;
  return count;
}

void words_free(struct words *WEAVEC_DROPS list) {
  for (size_t i = 0; i < list->length; i++) {
    free(list->items[i]);
    list->items[i] = NULL;
  }
  free(list->items);
  list->items = NULL;
  list->capacity = 0;
  list->length = 0;
}
