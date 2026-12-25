#include "words.h"

#include <stdio.h>

int main(int argc, char **argv) {
  struct words list = {0};
  char line[256];
  int status = 0;
  while (status == 0 && fgets(line, sizeof line, stdin))
    status = words_add(&list, line);
  printf("%zu words\n", list.length);
  for (int i = 1; i < argc; i++)
    printf("%zu %s\n", words_count(&list, argv[i]), argv[i]);
  words_free(&list);
  return status == 0 ? 0 : 1;
}
