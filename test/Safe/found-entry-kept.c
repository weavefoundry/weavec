// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0042, amendment 39: a struct keeps what a function found in it, if none of
// its members that borrow could have it.
#include <stddef.h>
#include <weavec.h>

struct diag { int errors; };
struct symbol { struct symbol *WEAVEC_OWNED next; int id; };
struct linker {
  struct diag *WEAVEC_BORROWED diag;
  struct symbol *WEAVEC_OWNED symbols;
  struct symbol *entry;
};
struct symbol *symbol_find(struct linker *ld WEAVEC_LIFETIMEBOUND, int id);

// No `struct diag` leads to a symbol: this one is the linker's own.
void find_entry(struct linker *ld, int id) {
  struct symbol *e = symbol_find(ld, id);
  ld->entry = e;
}

// A scope that is only lent has symbols too: the one found may be its.
struct scope { struct symbol *WEAVEC_OWNED symbols; };
struct unit {
  struct scope *WEAVEC_BORROWED outer;
  struct symbol *WEAVEC_OWNED symbols;
  struct symbol *entry;
};
struct symbol *unit_find(struct unit *u WEAVEC_LIFETIMEBOUND, int id);

void find_in_unit(struct unit *u, int id) {
  struct symbol *e = unit_find(u, id);
// expected-error@+1 {{'u' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  u->entry = e;
}

// So has what a lent object leads to, and a lent symbol is one.
struct module { struct scope *scope; };
struct program {
  struct module *WEAVEC_BORROWED module;
  struct symbol *WEAVEC_OWNED symbols;
  struct symbol *entry;
};
struct symbol *program_find(struct program *p WEAVEC_LIFETIMEBOUND, int id);

void find_in_program(struct program *p, int id) {
  struct symbol *e = program_find(p, id);
// expected-error@+1 {{'p' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  p->entry = e;
}

struct table {
  struct symbol *WEAVEC_BORROWED main;
  struct symbol *WEAVEC_OWNED symbols;
  struct symbol *entry;
};
struct symbol *table_find(struct table *t WEAVEC_LIFETIMEBOUND, int id);

void find_in_table(struct table *t, int id) {
  struct symbol *e = table_find(t, id);
// expected-error@+1 {{'t' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  t->entry = e;
}

// A `void *` may lead anywhere.
struct handle {
  void *WEAVEC_BORROWED user;
  struct symbol *WEAVEC_OWNED symbols;
  struct symbol *entry;
};
struct symbol *handle_find(struct handle *h WEAVEC_LIFETIMEBOUND, int id);

void find_in_handle(struct handle *h, int id) {
  struct symbol *e = handle_find(h, id);
// expected-error@+1 {{'h' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  h->entry = e;
}
