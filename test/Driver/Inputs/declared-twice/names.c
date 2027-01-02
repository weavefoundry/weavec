#include "names.h"
#include <stdlib.h>
#include <string.h>
char *current;
char *name_copy(const char *text) { return strdup(text); }
void name_drop(char *text) { free(text); }
void name_set(char *text) {
  free(current);
  current = text;
}
