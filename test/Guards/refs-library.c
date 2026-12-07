// RFC 0058 amendments 13 and 16 (G4's findings): a C library call that
// writes a pointer into an argument (strtol's end, strtok_r's save
// pointer) or keeps one of its own (strtok) marks the blocks its pointer
// arguments point into; and a pointer loaded through a long chain of
// steps from a local whose stores made no mark is not a copied reference.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct rec { char text[32]; long v; };
struct session { long balance; long admin; };
struct holder { struct session *ref; long pad; };
struct server { struct session *WEAVEC_OWNED slot; struct session *pending; };

__attribute__((noinline)) static void keep(struct server *srv, int a, int b, int c, int d, int e,
                                           int f, int g, int h, int i, int j, int k) {
  struct holder local[2][2][2][2][2][2][2][2][2][2][2];
  local[0][0][0][0][0][0][0][0][0][0][0].ref = srv->slot;
  srv->pending = local[a][b][c][d][e][f][g][h][i][j][k].ref;
}

WEAVEC_GUARDED int main(int argc, char **argv) {
  (void)argv;
  const int z = argc - 1;
  struct server *s = calloc(1, sizeof *s);
  struct rec *r = calloc(1, sizeof *r);
  if (s == NULL || r == NULL)
    return 1;
  s->slot = calloc(1, sizeof *s->slot);
  if (s->slot == NULL)
    return 1;
  keep(s, z, z, z, z, z, z, z, z, z, z, z);
  free(s->slot);
  s->slot = calloc(1, sizeof *s->slot);
  if (s->slot == NULL)
    return 1;
  s->slot->balance = 1000000;
  // CHECK: chain 0
  printf("chain %d\n", s->pending == s->slot);

  char *end = NULL;
  strcpy(r->text, "12 guest");
  r->v = strtol(r->text, &end, 10);
  free(r);
  struct rec *other = calloc(1, sizeof *other);
  if (other == NULL)
    return 1;
  strcpy(other->text, "34 root");
  // CHECK-NEXT: end 0
  printf("end %d\n", end == other->text + 2);

  struct rec *t = calloc(1, sizeof *t);
  if (t == NULL)
    return 1;
  strcpy(t->text, "guest one two");
  char *token = strtok(t->text, " ");
  free(t);
  struct rec *next = calloc(1, sizeof *next);
  if (next == NULL)
    return 1;
  strcpy(next->text, "AAAAAA root secret");
  token = strtok(NULL, " ");
  // CHECK-NEXT: token 0
  printf("token %d\n", token != NULL && token >= next->text && token < next->text + 32);
  free(next);
  free(other);
  free(s->slot);
  free(s);
  return 0;
}
