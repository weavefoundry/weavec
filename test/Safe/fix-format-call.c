// RFC 0041 amendment 34: a call through '...' with a literal that takes as many
// arguments as there are says what the function reads. The attribute goes on its
// declaration, and is one fix for every such call.
// RUN: rm -rf %t && mkdir -p %t && grep -v 'RUN\|CHECK' %s > %t/f.c
// RUN: cd %t && not env WEAVEC_CACHE_DIR=%t/cache %weavec check f.c 2>&1 | FileCheck %s --check-prefix=ERROR
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// ERROR: error: a pointer is passed to 'log_message' through '...', and nothing says how it is read [weavec-safe:variadic]
// ERROR: fix (likely): declare 'log_message' with '__attribute__((format(printf, 2, 3)))'
// ERROR: error: a pointer is passed to 'execute' through '...'
// ERROR-NOT: declare 'execute' with
// FIX: 1 edit in 1 file
// CHECK: __attribute__((format(printf, 2, 3))) void log_message(int level, const char *format, ...);
// CHECK: {{^}}void execute(const char *text, ...);
void log_message(int level, const char *format, ...);
void execute(const char *text, ...);

void f(const char *why) { log_message(1, "getsockname() error: %s", why); }
void g(const char *why, int n) { log_message(1, "%*d%% of %s", 3, n, why); }
void h(const char *why) { execute("run", why, 0); }
