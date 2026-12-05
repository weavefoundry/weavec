// RFC 0057 §3.6, rule foreign-call: what a safe function's call reaches
// that no code WeaveC compiled defines is the link's to refuse
// (test/Driver/foreign-link.c); when the unit compiles, the one error is a
// pointer passed through '...' to such a function with no contract that
// says what is done with it (a format). The function is foreign for that
// error when a contract or a system header declares it; one the program's
// own header declares may be another unit's, and its call is `variadic`'s.
// A row of the table, a declared contract with a format, and a call that
// passes no pointer are accepted, and so is any call made by a function
// that is not safe. §5.1, rule
// escape: a foreign function that keeps a pointer (a contract's
// WEAVEC_ESCAPES parameter, a row's `kept`) is not given the address of a
// local, which nothing would check when the library used it later; a
// static local, a global and a block of the heap are accepted, and so is
// a local lent to a parameter the library does not keep.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <stdio.h>
#include <sys/ioctl.h>

int lib_log(int level, const char *format, ...);
int lib_control(int fd, unsigned long request, ...);
int lib_plain(const char *name);
WEAVEC_FOREIGN int lib_trace(const char *WEAVEC_NULL_TERMINATED format, ...)
    __attribute__((format(printf, 1, 2)));
WEAVEC_FOREIGN int lib_option(int handle, int option, ...);

WEAVEC_SAFE int calls(int fd, const char *WEAVEC_NULL_TERMINATED name) {
  char buffer[16];
  int n = printf("%s\n", name);         // a row of the table
  n += lib_trace("%s %d\n", name, fd);  // a contract with a format
  n += lib_control(fd, 7UL, 1);         // no pointer crosses
  n += lib_plain(name);                 // the link's to find
  n += ioctl(fd, 7UL, 1);               // no pointer crosses
  n += ioctl(fd, 9UL, buffer);          // expected-error {{a pointer is passed to 'ioctl' through '...', where no contract says what is done with it [weavec-safe:foreign-call]}}
  n += lib_log(2, "%s", name);          // expected-error {{a pointer is passed to 'lib_log' through '...', and nothing says how it is read [weavec-safe:variadic]}}
  n += lib_control(fd, 9UL, buffer);    // expected-error {{a pointer is passed to 'lib_control' through '...', and nothing says how it is read [weavec-safe:variadic]}}
  n += lib_option(fd, 3, buffer);       // expected-error {{a pointer is passed to 'lib_option' through '...', where no contract says what is done with it [weavec-safe:foreign-call]}}
  return n + lib_option(fd, 4, 1);
}

WEAVEC_GUARDED int adapter(int fd, char *WEAVEC_COUNTED_BY(16) buffer) {
  return lib_control(fd, 9UL, buffer);  // guarded: the audit lists it
}

struct app { int events; char name[16]; };
WEAVEC_FOREIGN void lib_listen(void (*callback)(void *user), void *WEAVEC_ESCAPES user);
WEAVEC_FOREIGN void lib_name(const char *WEAVEC_ESCAPES WEAVEC_NULL_TERMINATED name);
WEAVEC_FOREIGN void lib_read(const struct app *app);
int pthread_setspecific(unsigned long key, const void *value);
void seen(void *user);
static struct app shared;

WEAVEC_SAFE void keeps(struct app *WEAVEC_ESCAPES given, unsigned long key) {
  struct app local = {0};
  static struct app kept;
  char text[8] = "name";
  lib_listen(seen, &local);             // expected-error {{the address of 'local' is given to 'lib_listen', which keeps it, and 'local' ends with its scope [weavec-safe:escape]}}
  lib_listen(seen, &local.events);      // expected-error {{the address of 'local' is given to 'lib_listen', which keeps it, and 'local' ends with its scope [weavec-safe:escape]}}
  lib_listen(seen, local.name);         // expected-error {{the address of 'local' is given to 'lib_listen', which keeps it, and 'local' ends with its scope [weavec-safe:escape]}}
  lib_name(text);                       // expected-error {{the address of 'text' is given to 'lib_name', which keeps it, and 'text' ends with its scope [weavec-safe:escape]}}
  pthread_setspecific(key, &local);     // expected-error {{the address of 'local' is given to 'pthread_setspecific', which keeps it, and 'local' ends with its scope [weavec-safe:escape]}}
  lib_name((char[8]){"name"});          // expected-error {{the address of a compound literal is given to 'lib_name', which keeps it, and the literal ends with its scope [weavec-safe:escape]}}
  lib_listen(seen, &kept);
  lib_listen(seen, &shared);
  lib_listen(seen, given);
  lib_name("literal");
  lib_read(&local);                     // lent for the call
}

WEAVEC_GUARDED void keeps_guarded(void) {
  struct app local = {0};
  lib_listen(seen, &local);             // guarded: not checked by the rules
}
