// RFC 0049 amendment 30: a function declared through a typedef has its
// parameters there: an annotation goes in the typedef and in the definition, or
// in the definition alone if only the file declares the function.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec fix --no-mark a.c -- -fweavec-safe | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=HEADER < %t/a.h
// RUN: FileCheck %s --check-prefix=AFTER < %t/a.c
// FIX: 1 error before, 0 after
// HEADER: typedef int handler(struct s *s, const char *WEAVEC_ESCAPES start);
// HEADER: extern handler set;
// AFTER: static handler local;
// AFTER: int set(struct s *s, const char *WEAVEC_ESCAPES start) {
// AFTER: static int local(struct s *s, const char *start) {

//--- a.h
#include <weavec.h>
struct s {
  const char *name;
};
typedef int handler(struct s *s, const char *start);
extern handler set;
//--- a.c
#include "a.h"
static handler local;
int set(struct s *s, const char *start) {
  s->name = start;
  return local(s, "x");
}
static int local(struct s *s, const char *start) {
  return s->name == start;
}
