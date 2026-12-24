#include "words.h"

#include <stdio.h>

static int failures;

static void expect(int condition, const char *WEAVEC_NULL_TERMINATED what) {
  if (!condition) {
    fprintf(stderr, "FAILED: %s\n", what);
    failures++;
  }
}

int main(void) {
  struct words list = {0};
  expect(words_add(&list, "the cat and the dog") == 0, "the words fit");
  expect(list.length == 5, "five words");
  expect(words_count(&list, "the") == 2, "'the' occurs twice");
  expect(words_count(&list, "bird") == 0, "'bird' does not occur");
  words_free(&list);
  expect(list.length == 0, "the list is empty");
  return failures == 0 ? 0 : 1;
}
