// RFC 0059 §3: reading one member of a union that says no tag is one cause,
// however often it is read.
// RUN: not %weavec check %s -- | FileCheck %s

struct state { const char *base; long length; };
union stream { char size[64]; struct state inner; };

long length(const union stream *s) {
  return s->inner.length + (s->inner.base != 0);
}
char first(const union stream *s) { return s->inner.base[0]; }

// CHECK: check-causes.c:[[#@LINE-4]]:{{[0-9]+}}: error: reading union member 'inner' may reinterpret another member's bytes as a pointer [weavec-safe:union-pointer]
// CHECK: note: also at {{.*}}check-causes.c:[[#@LINE-5]]:{{[0-9]+}}, [[#@LINE-3]]:{{[0-9]+}}
// CHECK: weavec: 3 errors from 1 cause in 1 file
