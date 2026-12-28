// UNSUPPORTED: host-darwin
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O2 -g -fweavec-safe -shared -fPIC %t/doc.c -o %t/libdoc.so
// RUN: %weavec_cc -O2 -g -shared -fPIC %t/doc.c -o %t/libguarded.so
// RUN: %clang -shared -fPIC %t/late.c -o %t/liblate.so

// A program of another compiler, linked with the library.
// RUN: %clang %t/linked.c -L%t -ldoc -Wl,-rpath,%t -o %t/linked
// RUN: %t/linked 2>&1 | FileCheck --allow-empty --check-prefixes=LINKED,QUIET %s
// RUN: %clang %t/linked.c -L%t -ldoc -Wl,-rpath,%t -Wl,-z,now -Wl,-z,relro -o %t/now
// RUN: %t/now 2>&1 | FileCheck --check-prefixes=LINKED,QUIET %s
// (Its own stub is the address of `free` that every image finds.)
// RUN: %clang -no-pie -fno-pie -DSTUB %t/linked.c -L%t -ldoc -Wl,-rpath,%t -o %t/fixed
// RUN: %t/fixed 2>&1 | FileCheck --check-prefixes=LINKED,QUIET %s
// RUN: not --crash %t/linked twice 2>&1 | FileCheck --check-prefix=TWICE %s
// RUN: %clang %t/linked.c -L%t -lguarded -Wl,-rpath,%t -o %t/guarded
// RUN: %t/guarded 2>&1 | FileCheck --check-prefixes=NOTE,LINKED %s

// And one that loads it.
// RUN: %clang %t/loads.c -ldl -o %t/loads
// RUN: %t/loads %t/libdoc.so %t/liblate.so 2>&1 | FileCheck --check-prefixes=LOADS,QUIET %s

// RFC 0038 amendment 31: the C library's allocator serves a program that
// weavec-cc did not link. A block that a safe library returns is the arena's,
// and the program releases it with `free` all the same.

// QUIET-NOT: weavec:
// NOTE: weavec: note: the program's allocator is not WeaveC's
// LINKED: title of 3
// LINKED: grown title of 3
// LINKED: own block
// LINKED: line of text
// LINKED: done
// QUIET-NOT: weavec:
// TWICE: weavec: double-free

// LOADS: title of 5
// LOADS: title of 6
// LOADS: title of 7
// LOADS: same
// LOADS: done

//--- doc.c
#include "doc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct doc *WEAVEC_OWNED doc_new(int n) {
  struct doc *d = calloc(1, sizeof *d);
  if (d != NULL) {
    d->n = n;
    d->title = strdup("title");
  }
  return d;
}
void doc_free(struct doc *WEAVEC_OWNED d) {
  if (d != NULL)
    free(d->title);
  free(d);
}
char *WEAVEC_OWNED doc_text(const struct doc *d) {
  char *text = malloc(32);
  if (text != NULL)
    snprintf(text, 32, "%s of %d", d->title ? d->title : "none", d->n);
  return text;
}
// (Takes a block that the program allocated.)
void doc_take(char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED text) {
  if (text != NULL)
    puts(text);
  free(text);
}

//--- doc.h
#include <weavec.h>
struct doc {
  int n;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED title;
};
struct doc *WEAVEC_OWNED doc_new(int n);
void doc_free(struct doc *WEAVEC_OWNED d);
char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED doc_text(const struct doc *d);
void doc_take(char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED text);

//--- linked.c
#define _GNU_SOURCE
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct doc;
struct doc *doc_new(int);
void doc_free(struct doc *);
char *doc_text(const struct doc *);
void doc_take(char *);
int main(int argc, char **argv) {
  struct doc *d = doc_new(3);
  char *text = doc_text(d);
  puts(text);
  if (argc > 1) {
    free(text);
    free(text);
  }
  size_t length = strlen(text);
  if (malloc_usable_size(text) <= length)
    abort();
  text = realloc(text, 4096);
  memmove(text + 6, text, length + 1);
  memcpy(text, "grown ", 6);
  puts(text);
  fflush(stdout);
  free(text);
  doc_take(strdup("own block"));
  fflush(stdout);
  // The C library's own calls: it makes the block larger.
  FILE *in = tmpfile();
  fputs("line of text, which is longer than what there is room for\n", in);
  rewind(in);
  text = doc_text(d);
  size_t size = 32;
  if (getline(&text, &size, in) < 0)
    abort();
  puts(text);
  free(text);
  fclose(in);
  for (int i = 0; i < 100000; ++i)
    free(doc_text(d));
  doc_free(d);
#ifdef STUB
  void (*volatile release)(void *) = free;
  d = doc_new(1);
  release(doc_text(d));
  doc_free(d);
#endif
  void *p = malloc(10);
  free(p);
  puts("done");
  return 0;
}

//--- late.c
#include <stdlib.h>
void late_free(void *p) { free(p); }

//--- loads.c
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
struct doc;
int main(int argc, char **argv) {
  if (argc < 3)
    return 1;
  void (*before)(void *) = (void (*)(void *))dlsym(RTLD_DEFAULT, "free");
  before(malloc(10));
  void *library = dlopen(argv[1], RTLD_NOW);
  if (library == NULL) {
    puts(dlerror());
    return 1;
  }
  struct doc *(*make)(int) = (struct doc * (*)(int)) dlsym(library, "doc_new");
  char *(*text)(const struct doc *) =
      (char *(*)(const struct doc *))dlsym(library, "doc_text");
  void (*drop)(struct doc *) = (void (*)(struct doc *))dlsym(library, "doc_free");
  for (int i = 5; i < 8; ++i) {
    struct doc *d = make(i);
    char *t = text(d);
    puts(t);
    fflush(stdout);
    if (i == 5) {
      free(t);
    } else if (i == 6) {
      ((void (*)(void *))dlsym(RTLD_DEFAULT, "free"))(t);
    } else {
      void *late = dlopen(argv[2], RTLD_NOW);
      ((void (*)(void *))dlsym(late, "late_free"))(t);
    }
    drop(d);
  }
  puts(dlsym(RTLD_NEXT, "puts") == dlsym(RTLD_DEFAULT, "puts") ? "same"
                                                               : "other");
  puts("done");
  return 0;
}
