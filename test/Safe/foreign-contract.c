// RFC 0057 §3: a contract is the prototype of a function that code WeaveC
// did not compile defines, declared again WEAVEC_FOREIGN with the
// annotations a function of the program has. Each form is accepted here,
// and each wrong one is bad-annotation.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <stddef.h>
#include <stdlib.h>
#include <unistd.h>

// §3.1: bounds from parameters, a constant, a string; a handle (a pointer
// to a type the library keeps to itself); an owner made and released.
struct z_handle;
struct lib_entry { const char *name; char *data; size_t len; };

WEAVEC_FOREIGN int lib_read(struct z_handle *h, char *WEAVEC_COUNTED_BY(n) out, size_t n);
WEAVEC_FOREIGN int lib_sum(const int *WEAVEC_COUNTED_BY(4) four);
WEAVEC_FOREIGN size_t lib_length(const char *WEAVEC_NULL_TERMINATED text);
WEAVEC_FOREIGN struct z_handle *WEAVEC_OWNED lib_open(const char *WEAVEC_NULL_TERMINATED path);
WEAVEC_FOREIGN void lib_close(struct z_handle *WEAVEC_OWNED h);
WEAVEC_FOREIGN const char *WEAVEC_NULL_TERMINATED lib_name(struct z_handle *h WEAVEC_LIFETIMEBOUND);
WEAVEC_FOREIGN void lib_keep(struct z_handle *h, int *WEAVEC_ESCAPES slot);

// §3.2: a count read through a pointer when the call is made.
WEAVEC_FOREIGN int lib_pack(unsigned char *WEAVEC_COUNTED_BY(*out_len) out, unsigned long *out_len,
                            const unsigned char *WEAVEC_COUNTED_BY(in_len) in, unsigned long in_len);

// §3.3: a member of a struct the library's header defines.
WEAVEC_FOREIGN_FIELD(struct lib_entry, data, WEAVEC_COUNTED_BY(len));
WEAVEC_FOREIGN_FIELD(struct lib_entry, name, WEAVEC_NULL_TERMINATED);
WEAVEC_FOREIGN int lib_next(struct z_handle *h, struct lib_entry *entry);

// §3.4: a global the library defines.
WEAVEC_FOREIGN extern const char *WEAVEC_NULL_TERMINATED lib_version;

WEAVEC_SAFE int uses(const char *WEAVEC_NULL_TERMINATED path) {
  char line[64];
  unsigned char packed[32];
  unsigned long room = sizeof(packed);
  int four[4] = {1, 2, 3, 4};
  struct lib_entry entry = {0};
  struct z_handle *WEAVEC_OWNED h = lib_open(path);
  if (h == NULL)
    return -1;
  int n = lib_read(h, line, sizeof(line)) + lib_sum(four) +
          (int)lib_length(lib_name(h)) + (int)lib_length(lib_version);
  n += lib_pack(packed, &room, (const unsigned char *)line, sizeof(line));
  if (lib_next(h, &entry) == 0 && entry.len > 2)
    n += entry.data[2] + entry.name[0];
  lib_close(h);
  return n;
}

// What a contract cannot be.
WEAVEC_FOREIGN int defined_here(int *p) { return *p; } // expected-error {{WEAVEC_FOREIGN is on the definition of 'defined_here': a contract is the declaration of a function that code WeaveC did not compile defines [weavec-safe:bad-annotation]}}
WEAVEC_FOREIGN char *getenv(const char *name);          // expected-error {{'getenv' has a row of the library table, which is its contract [weavec-safe:bad-annotation]}}
WEAVEC_FOREIGN int lib_global = 3;                     // expected-error {{WEAVEC_FOREIGN is on the definition of 'lib_global': a contract is the 'extern' declaration of a global that code WeaveC did not compile defines [weavec-safe:bad-annotation]}}
WEAVEC_FOREIGN extern char *optarg;                    // expected-error {{'optarg' has a row of the library table, which is its contract [weavec-safe:bad-annotation]}}

// A count read through a pointer is a contract's alone, names a pointer to
// an integer, and bounds no result.
int program_fill(char *WEAVEC_COUNTED_BY(*n) out, size_t *n); // expected-error {{'*n' in the bound is a count read through a pointer, which only a parameter of a contract (a WEAVEC_FOREIGN declaration with no body) may have [weavec-safe:bad-annotation]}}
WEAVEC_FOREIGN int lib_bad_count(char *WEAVEC_COUNTED_BY(*what) out, char **what); // expected-error {{'*what' in the bound names no parameter of 'lib_bad_count' that points to an integer [weavec-safe:bad-annotation]}}
WEAVEC_FOREIGN char *WEAVEC_COUNTED_BY(*n) lib_bad_result(size_t *n); // expected-error {{'*n' in the bound is a count read through a pointer, which only a parameter of a contract (a WEAVEC_FOREIGN declaration with no body) may have [weavec-safe:bad-annotation]}}

// A member's contract names a pointer member, once, with a member's
// annotations, of a struct that does not annotate it itself.
struct own_entry { char *WEAVEC_COUNTED_BY(len) data; size_t len; };
WEAVEC_FOREIGN_FIELD(struct lib_entry, len, WEAVEC_COUNTED_BY(len)); // expected-error {{WEAVEC_FOREIGN_FIELD names 'len' of 'struct lib_entry', which is no pointer member of a struct or a union [weavec-safe:bad-annotation]}}
WEAVEC_FOREIGN_FIELD(struct lib_entry, data, WEAVEC_COUNTED_BY(4)); // expected-error {{a second WEAVEC_FOREIGN_FIELD for 'data' of 'struct lib_entry' says something else than the first [weavec-safe:bad-annotation]}}
WEAVEC_FOREIGN_FIELD(struct own_entry, data, WEAVEC_COUNTED_BY(len)); // expected-error {{WEAVEC_FOREIGN_FIELD names 'data' of 'struct own_entry', whose own declaration has an annotation [weavec-safe:bad-annotation]}}
struct other_entry { char *data; };
WEAVEC_FOREIGN_FIELD(struct other_entry, data, WEAVEC_ESCAPES); // expected-error {{WEAVEC_FOREIGN_FIELD gives 'data' of 'struct other_entry' an annotation that is a parameter's [weavec-safe:bad-annotation]}}

// A bound that is an end is a parameter's (the call compares the bytes from
// the pointer to it); typed memory keeps a count beside a member's pointer
// and no end, so a struct with such a member is not given to foreign code.
WEAVEC_FOREIGN int lib_span(char *WEAVEC_ENDED_BY(end) begin, char *end);
struct own_range { char *WEAVEC_ENDED_BY(end) begin; char *end; };
struct lib_range { char *begin; char *end; };
WEAVEC_FOREIGN_FIELD(struct lib_range, begin, WEAVEC_ENDED_BY(end));
struct lib_ranges { struct lib_range *first; size_t count; };
WEAVEC_FOREIGN int lib_range_fill(struct own_range *range); // expected-error {{the contract of 'lib_range_fill' gives foreign code 'begin' of 'struct own_range', which WEAVEC_ENDED_BY bounds: typed memory keeps a count beside its pointer, and no end [weavec-safe:bad-annotation]}}
WEAVEC_FOREIGN int lib_range_sum(struct lib_range range); // expected-error {{the contract of 'lib_range_sum' gives foreign code 'begin' of 'struct lib_range', which WEAVEC_ENDED_BY bounds: typed memory keeps a count beside its pointer, and no end [weavec-safe:bad-annotation]}}
WEAVEC_FOREIGN struct lib_ranges *lib_ranges_all(void); // expected-error {{the contract of 'lib_ranges_all' gives foreign code 'begin' of 'struct lib_range', which WEAVEC_ENDED_BY bounds: typed memory keeps a count beside its pointer, and no end [weavec-safe:bad-annotation]}}
WEAVEC_FOREIGN extern struct lib_range lib_whole; // expected-error {{the contract of 'lib_whole' gives foreign code 'begin' of 'struct lib_range', which WEAVEC_ENDED_BY bounds: typed memory keeps a count beside its pointer, and no end [weavec-safe:bad-annotation]}}

// The library's own prototype may come before the contract or after it (a
// build that names the contracts' header with -fweavec-contracts): every
// declaration of the function says what the contract says.
char *lib_early(size_t n);
WEAVEC_FOREIGN char *WEAVEC_COUNTED_BY(n) WEAVEC_OWNED lib_early(size_t n);
WEAVEC_FOREIGN char *WEAVEC_COUNTED_BY(n) WEAVEC_OWNED lib_late(size_t n);
char *lib_late(size_t);

WEAVEC_SAFE int orders(size_t n) {
  char *WEAVEC_COUNTED_BY(n) WEAVEC_OWNED early = lib_early(n);
  char *WEAVEC_COUNTED_BY(n) WEAVEC_OWNED late = lib_late(n);
  int result = (early != NULL && n > 1 ? early[1] : 0) +
               (late != NULL && n > 1 ? late[1] : 0);
  free(early);
  free(late);
  return result;
}
