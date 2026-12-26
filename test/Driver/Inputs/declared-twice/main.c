#include <stdlib.h>
#include <string.h>
extern char *current;
extern char *name_copy(const char *text);
void name_drop(char *);
void name_set(char *text);
int main(void) {
  char *a = name_copy("x");
  name_drop(a);
  name_set(name_copy("y"));
  return current == NULL || strcmp(current, "y") != 0;
}
