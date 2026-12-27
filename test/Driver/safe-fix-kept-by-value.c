// RFC 0069 amendment 1: `weavec fix` says it of a struct given by value, before
// the parameter's name.
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec fix v.c -- -fweavec-safe
// RUN: %weavec_cc -fsyntax-only -fweavec-safe v.c
// RUN: grep "void init(struct decoder .d, struct source WEAVEC_KEPT_BY(d) src);" v.h
// RUN: grep "void pass(struct decoder .d, struct source WEAVEC_KEPT_BY(d) src) {" v.c
// RUN: grep "void whole(struct decoder .d, struct source WEAVEC_KEPT_BY(d));" v.h
// RUN: grep "void looked(struct decoder .d, struct source src);" v.h

//--- v.h
#include <stddef.h>
#include <weavec.h>
struct source { size_t (*read)(void *user, unsigned char *buf, size_t n); void *WEAVEC_BORROWED user; };
struct decoder { struct source src; int n; };
void init(struct decoder *d, struct source src);
void pass(struct decoder *d, struct source src);
void parts(struct decoder *d, void *user);
void whole(struct decoder *d, struct source);
void looked(struct decoder *d, struct source src);
//--- v.c
#include "v.h"
void init(struct decoder *d, struct source src) { d->src = src; }
void pass(struct decoder *d, struct source src) { init(d, src); }
void parts(struct decoder *d, void *user) { d->src = (struct source){NULL, user}; }
void whole(struct decoder *d, struct source src) { *d = (struct decoder){.src = src}; }
void looked(struct decoder *d, struct source src) { d->n = src.user != NULL; }
