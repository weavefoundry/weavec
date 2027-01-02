// RFC 0054 amendment 39: a 'void *' converted to a pointer to a struct that the
// file does not define is checked by the type's name.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %t/db.c %t/main.c -o %t/fast
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe -fweavec-safe-checks=full %t/db.c %t/main.c -o %t/full
// RUN: %t/fast | FileCheck %t/main.c
// RUN: %t/full | FileCheck %t/main.c
// RUN: not --crash %t/fast 1 2>&1 | FileCheck %t/main.c --check-prefix=BLOCK
// RUN: not --crash %t/full 1 2>&1 | FileCheck %t/main.c --check-prefix=BLOCK
// RUN: not --crash %t/fast 1 2 2>&1 | FileCheck %t/main.c --check-prefix=OUTER
// RUN: not --crash %t/fast 1 2 3 2>&1 | FileCheck %t/main.c --check-prefix=ELEMENT
// RUN: not --crash %t/fast 1 2 3 4 2>&1 | FileCheck %t/main.c --check-prefix=TEXT

//--- db.h
#include <weavec.h>
struct db; struct other;
struct db *WEAVEC_OWNED db_new(void);
void db_free(struct db *WEAVEC_OWNED db);
int db_key(const struct db *db);
struct other *WEAVEC_OWNED other_new(void);
void other_free(struct other *WEAVEC_OWNED db);
struct db *db_global(void);
struct server;
struct server *WEAVEC_OWNED server_new(void);
void server_free(struct server *WEAVEC_OWNED);
struct db *server_db(struct server *s WEAVEC_LIFETIMEBOUND);
struct other *server_other(struct server *s WEAVEC_LIFETIMEBOUND);

//--- db.c
#include "db.h"
#include <stdlib.h>
struct db { char *name; int key; };
struct other { char *name; int key; int more; };
struct server { int port; struct db db; struct other others[2]; };
static struct db global = {.key = 9};
struct db *WEAVEC_OWNED db_new(void) { struct db *d = calloc(1, sizeof *d); if (!d) abort(); d->key = 7; return d; }
void db_free(struct db *WEAVEC_OWNED db) { free(db); }
int db_key(const struct db *db) { return db->key; }
struct other *WEAVEC_OWNED other_new(void) { struct other *d = calloc(1, sizeof *d); if (!d) abort(); d->key = 8; return d; }
void other_free(struct other *WEAVEC_OWNED db) { free(db); }
struct db *db_global(void) { return &global; }
struct server *WEAVEC_OWNED server_new(void) { struct server *d = calloc(1, sizeof *d); if (!d) abort(); d->db.key = 5; return d; }
void server_free(struct server *WEAVEC_OWNED s) { free(s); }
struct db *server_db(struct server *s WEAVEC_LIFETIMEBOUND) { return &s->db; }
struct other *server_other(struct server *s WEAVEC_LIFETIMEBOUND) { return &s->others[1]; }

//--- main.c
#include "db.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
typedef int (*visit)(void *ctx);
static int key_of(void *ctx) {
  struct db *db = ctx;
  return db_key(db);
}
static int in_dir(void *ctx) {
  DIR *d = ctx;
  return readdir(d) != NULL;
}
static int by_key(const void *a, const void *b) {
  struct db *const *x = a, *const *y = b;
  return db_key(*x) - db_key(*y);
}
__attribute__((noinline)) static int call(visit v, void *ctx) { return v(ctx); }
int main(int argc, char **argv) {
  struct db *db = db_new();
  struct server *s = server_new();
  struct other *o = other_new();
  // A block, a global, a member; and what the C library made.
  // CHECK: 7 9 5
  printf("%d %d %d\n", call(key_of, db), call(key_of, db_global()),
         call(key_of, server_db(s)));
  DIR *d = opendir(".");
  if (d) {
    // CHECK-NEXT: 1
    printf("%d\n", call(in_dir, d));
    closedir(d);
  }
  struct db **all = calloc(2, sizeof *all);
  if (!all)
    abort();
  all[0] = db_global();
  all[1] = db;
  qsort(all, 2, sizeof *all, by_key);
  // CHECK-NEXT: 7 9
  printf("%d %d\n", db_key(all[0]), db_key(all[1]));
  free(all);
  fflush(stdout);
  // BLOCK: weavec: bad-cast at {{.*}}main.c:7{{(:[0-9]+)?}}: 0x{{[0-9a-f]+}} is not a 'struct db'
  // BLOCK-NEXT: #0
  // BLOCK: heap object of type 'struct other'
  if (argc == 2)
    call(key_of, o);
  // OUTER: is not a 'struct db'
  // OUTER: 0 bytes inside the 56-byte heap object of type 'struct server'
  if (argc == 3)
    call(key_of, s);
  // ELEMENT: is not a 'struct db'
  // ELEMENT: 40 bytes inside the 56-byte heap object of type 'struct server'
  if (argc == 4)
    call(key_of, server_other(s));
  // TEXT: is not a 'struct db'
  if (argc == 5)
    call(key_of, argv[1]);
  db_free(db);
  server_free(s);
  other_free(o);
  return 0;
}
