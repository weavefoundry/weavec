// Threads that return blocks, which the function that joins them releases
// (RFC 0067, amendment 16).
// RUN: %convert %s
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct words {
  int count;
  size_t longest;
};
static void *scan(void *arg) {
  const char *text = arg;
  struct words *words = calloc(1, sizeof *words);
  if (words == NULL)
    return NULL;
  while (*text != '\0') {
    text += strspn(text, " ");
    size_t length = strcspn(text, " ");
    if (length == 0)
      break;
    words->count++;
    if (length > words->longest)
      words->longest = length;
    text += length;
  }
  return words;
}
// Threads that are given a number, and return one.
static void *square(void *arg) {
  intptr_t n = (intptr_t)arg;
  return (void *)(n * n);
}
static long squares(void) {
  pthread_t threads[4];
  void *results[4];
  long sum = 0;
  int started = 0;
  for (; started < 4; started++)
    if (pthread_create(&threads[started], NULL, square,
                       (void *)(intptr_t)started) != 0)
      break;
  for (int i = 0; i < started; i++) {
    pthread_join(threads[i], &results[i]);
    sum += (long)(intptr_t)results[i];
  }
  return sum;
}
int main(void) {
  char lines[3][32] = {"to be or not to be", "that is the question", ""};
  pthread_t threads[3];
  int started = 0;
  for (; started < 3; started++)
    if (pthread_create(&threads[started], NULL, scan, lines[started]) != 0)
      break;
  int count = 0;
  size_t longest = 0;
  for (int i = 0; i < started; i++) {
    void *result;
    pthread_join(threads[i], &result);
    struct words *words = result;
    if (words == NULL)
      continue;
    count += words->count;
    if (words->longest > longest)
      longest = words->longest;
    free(words);
  }
  printf("%d %zu %ld\n", count, longest, squares());
  return 0;
}
