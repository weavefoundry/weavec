// RFC 0051 amendment 26: what a signal handler may do. Its body uses its own
// locals, `volatile sig_atomic_t`, lock-free atomics, `errno`, what the system
// gave it, and the functions that POSIX lets a handler call.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify %s
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -DRUN %s -o %t && %t
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include <weavec.h>

static volatile sig_atomic_t stops, reaped, wake = -1, sender;

static void on_stop(int number) {
  if (++stops > 1)
    _exit(130);
  signal(number, on_stop);
}

// The status as macOS's <sys/wait.h> reads it.
#define EXITED(x) (((*(int *)&(x)) & 0177) == 0)

// A pipe that wakes the program's loop.
static void on_wake(int number) {
  const int saved = errno;
  const char byte = (char)number;
  if (wake >= 0)
    (void)!write(wake, &byte, 1);
  errno = saved;
}

static void on_child(int number) {
  (void)number;
  int saved = errno, status;
  pid_t child;
  while ((child = waitpid(-1, &status, WNOHANG)) > 0)
    if (WIFEXITED(status) && EXITED(status) && WEXITSTATUS(status) == 7)
      reaped++;
  errno = saved;
}

static void say(int number) {
  static const char text[] = "bye\n";
  char line[16] = "signal 00\n";
  line[7] = (char)('0' + number / 10 % 10);
  line[8] = (char)('0' + number % 10);
  (void)!write(STDOUT_FILENO, line, strlen(line));
  (void)!write(STDOUT_FILENO, "bye\n", sizeof text - 1);
}
static void on_say(int number) {
  switch (number) {
  case SIGHUP:
  case SIGUSR2:
    write(STDERR_FILENO, "", 0);
    break;
  default:
    return;
  }
}

static void on_info(int number, siginfo_t *info, void *context) {
  (void)number;
  (void)context;
  sender = info->si_pid;
}

static int catch_all(const int *WEAVEC_COUNTED_BY(n) numbers, size_t n,
                     void (*unused)(int)) {
  (void)unused;
  for (size_t i = 0; i < n; i++)
    if (signal(numbers[i], on_stop) == SIG_ERR)
      return -1;
  return 0;
}

static int watch(void) {
  struct sigaction action = {.sa_sigaction = on_info, .sa_flags = SA_SIGINFO};
  sigemptyset(&action.sa_mask);
  if (sigaction(SIGUSR1, &action, NULL) != 0)
    return -1;
  struct sigaction child = {.sa_handler = on_child, .sa_flags = SA_RESTART};
  sigemptyset(&child.sa_mask);
  return sigaction(SIGCHLD, &child, NULL);
}

#ifndef RUN
static int counts;
static int wake_ends[2];
static volatile int once;
static struct { int n; } state;
static void counted(int number) { counts += number; }
static void woken(int number) {
  const char byte = (char)number;
  (void)!write(wake_ends[1], &byte, 1);
}
static void told(int number) { printf("signal %d\n", number); }
static void leaves(int number) { exit(number); }
static void inner(int number) { state.n = number; }
static void outer(int number) { inner(number); }
static void kept(int number) {
  static int calls;
  calls += number;
}
static void two_lines(int number) {
  (void)number;
  fprintf(stderr,
          "bye\n");
}
extern void elsewhere(int);
void refused(void (*given)(int)) {
  signal(SIGINT, counted); // expected-error {{'signal' registers a handler that runs between any two instructions of the program}} expected-note {{'counts' (line 95) may be half changed in a handler: declare it 'volatile sig_atomic_t'; let the handler set a flag that the program reads, or write a byte to a pipe; or wait for the signal with 'sigwait' on a thread; or register the handler in a WEAVEC_GUARDED function}} expected-note {{explains this rule}}
  signal(SIGINT, woken);     // expected-error {{'signal' registers}} expected-note {{'wake_ends[1]' (line 98) may}}
  signal(SIGINT, told);      // expected-error {{'signal' registers}} expected-note {{(line 100): 'printf' is no function that a handler may call ('write' and '_exit' are);}}
  signal(SIGINT, leaves);    // expected-error {{'signal' registers}} expected-note {{'exit(number)' (line 101): 'exit' is no function}}
  signal(SIGINT, outer);     // expected-error {{'signal' registers}} expected-note {{'state.n' (line 102) may}}
  signal(SIGINT, kept);      // expected-error {{'signal' registers}} expected-note {{'static int calls;' (line 105) is more than a handler may do}}
  signal(SIGINT, two_lines); // expected-error {{'signal' registers}} expected-note {{'fprintf(stderr, …' (line 110)}}
  signal(SIGINT, elsewhere); // expected-error {{'signal' registers}} expected-note {{define 'elsewhere' in this file; let}}
  signal(SIGINT, given);     // expected-error {{'signal' registers}} expected-note {{name the handler here; let}}
  signal(SIGSEGV, on_stop);  // expected-error {{'signal' registers}} expected-note {{this signal says that the program did something wrong, and the runtime already reports what; to handle it yourself, register the handler in a WEAVEC_GUARDED function}}
  struct sigaction action = {.sa_handler = told};
  sigaction(SIGINT, &action, NULL); // expected-error {{'sigaction' registers}} expected-note {{'printf' is no function}}
}
#endif

int main(void) {
  int ends[2];
  if (pipe(ends) != 0 || watch() != 0)
    return 1;
  wake = ends[1];
  signal(SIGALRM, on_wake);
  signal(SIGUSR2, on_say);
  const int numbers[] = {SIGINT, SIGTERM};
  if (catch_all(numbers, 2, on_say) != 0)
    return 2;
  raise(SIGALRM);
  char byte = 0;
  if (read(ends[0], &byte, 1) != 1 || byte != SIGALRM)
    return 3;
  raise(SIGUSR1);
  raise(SIGUSR2);
  if (sender != getpid())
    return 4;
  const pid_t child = fork();
  if (child == 0)
    _exit(7);
  while (reaped == 0)
    poll(NULL, 0, 1);
  say(SIGTERM);
  raise(SIGTERM);
  return stops == 1 && reaped == 1 ? 0 : 5;
}
