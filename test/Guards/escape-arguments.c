// RFC 0048 §7: the strings of `argv` and of the environment lie on the main
// thread's stack, above every frame, and live as long as the process: a safe
// function keeps a pointer to one. (glibc gives the stack's top rounded up
// to a page, so whether they were below it changed with their length and
// from run to run: the program starts itself with environments of many
// lengths.) The address of a local still stops.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: not --crash %t local 2>&1 | FileCheck %s --check-prefix=LOCAL
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0
// RUN: %t.0 | FileCheck %s
// RUN: not --crash %t.0 local 2>&1 | FileCheck %s --check-prefix=LOCAL
// CHECK: 64 kept
// LOCAL: weavec: stack-escape at {{.*}}escape-arguments.c:{{[0-9:]+}}: access at
// LOCAL: inside 'local'
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <weavec.h>

struct options {
  const char *input;
  const char *variable;
};

static void set(struct options *o, const char *WEAVEC_ESCAPES path,
                const char *WEAVEC_ESCAPES variable) {
  o->input = path;
  o->variable = variable;
}

WEAVEC_GUARDED static int keep_local(struct options *o) {
  char local[8] = "local";
  set(o, local, local);
  return o->input[0];
}

WEAVEC_GUARDED static int start(char *self, size_t length) {
  static char variable[4096];
  memset(variable, 'x', length);
  variable[0] = 'P';
  variable[1] = '=';
  variable[length] = '\0';
  char *arguments[] = {self, "keep", "file.txt", NULL};
  char *environment[] = {variable, NULL};
  const pid_t child = fork();
  if (child == 0) {
    execve(self, arguments, environment);
    _exit(1);
  }
  int status = 1;
  return child > 0 && waitpid(child, &status, 0) == child && status == 0;
}

WEAVEC_GUARDED int main(int argc, char **argv, char **envp) {
  struct options o = {0};
  if (argc > 2) {
    set(&o, argv[2], envp[0]);
    return strcmp(o.input, "file.txt") != 0 || o.variable[0] != 'P';
  }
  if (argc > 1)
    return keep_local(&o);
  int kept = 0;
  for (size_t length = 2; length < 4096; length += 64)
    kept += start(argv[0], length);
  printf("%d kept\n", kept);
  return 0;
}
