// '%p' prints an address: 'printf' reads and changes nothing through it, in the
// form that _FORTIFY_SOURCE calls too, which its header declares with no format.
// RUN: %weavec_cc -fweavec-safe -O0 -fsyntax-only -Werror %s
// RUN: %weavec_cc -fweavec-safe -O2 -fsyntax-only -Werror %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
};

void show(const char *label, struct node *n) {
  struct node *next = n->next;
  printf("%s %p\n", label, (void *)n);
  if (n->next != NULL)
    fprintf(stderr, "%d %p %p\n", 1, (void *)n, (void *)n->next);
  // (Still what 'n' owns.)
  printf("%p\n", (void *)next);
  char text[64];
  snprintf(text, sizeof text, "%p", (void *)next);
  puts(text);
}
