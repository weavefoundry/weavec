#ifndef WORDS_H
#define WORDS_H

#include <stddef.h>
#include <weavec.h>

/* A growing list of words. A zeroed list is empty. */
struct words {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) items;
  size_t capacity;
  size_t length;
};

/* Adds a copy of each word of `text`, which are what lies between spaces.
 * Returns 0, or -1 if there is no memory. */
int words_add(struct words *list, const char *WEAVEC_NULL_TERMINATED text);

/* How many of the words are `word`. */
size_t words_count(const struct words *list,
                   const char *WEAVEC_NULL_TERMINATED word);

/* Releases the words, and leaves the list empty. */
void words_free(struct words *WEAVEC_DROPS list);

#endif
