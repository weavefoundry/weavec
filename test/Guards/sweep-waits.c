// RFC 0036 amendment 11: a sweep stops the other threads with a signal, and
// what they wait in goes on, for as long as it was asked to: no EINTR in a
// program that handles no signal. A signal of the program still ends a wait.
// UNSUPPORTED: host-darwin
// RUN: %weavec_cc -std=gnu17 -g -O2 %s -o %t -lpthread
// RUN: %t | FileCheck %s
// CHECK: every wait went on
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static _Atomic int stop, wrong;
static int pairs[2];

static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

/* Expects a wait of `length` seconds or more to end as it should have. */
#define EXPECT(what, length, condition)                                        \
  do {                                                                         \
    const double from = now();                                                 \
    errno = 0;                                                                 \
    if (!(condition) || now() - from < (length) - 0.002) {                     \
      printf("%s: errno %d (%s) after %.3f s\n", what, errno,                  \
             strerror(errno), now() - from);                                   \
      ++wrong;                                                                 \
    }                                                                          \
  } while (0)

static void *polls(void *unused) {
  while (!stop) {
    struct pollfd fd = {pairs[0], POLLIN, 0};
    const struct timespec time = {0, 30000000};
    EXPECT("poll", 0.03, poll(&fd, 1, 30) == 0);
    EXPECT("ppoll", 0.03, ppoll(&fd, 1, &time, NULL) == 0);
  }
  return unused;
}
static void *selects(void *unused) {
  while (!stop) {
    struct timeval time = {0, 30000};
    fd_set set;
    FD_ZERO(&set);
    FD_SET(pairs[0], &set);
    EXPECT("select", 0.03, select(pairs[0] + 1, &set, NULL, NULL, &time) == 0);
  }
  return unused;
}
static void *epolls(void *unused) {
  const int fd = epoll_create1(0);
  struct epoll_event event = {.events = EPOLLIN};
  epoll_ctl(fd, EPOLL_CTL_ADD, pairs[0], &event);
  while (!stop)
    EXPECT("epoll_wait", 0.03, epoll_wait(fd, &event, 1, 30) == 0);
  close(fd);
  return unused;
}
static void *sleeps(void *unused) {
  while (!stop) {
    const struct timespec time = {0, 30000000};
    struct timespec rest = {0, 0};
    struct timespec until;
    EXPECT("nanosleep", 0.03, nanosleep(&time, NULL) == 0);
    EXPECT("nanosleep, with the rest", 0.03, nanosleep(&time, &rest) == 0);
    EXPECT("usleep", 0.03, usleep(30000) == 0);
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += (until.tv_nsec + 30000000) / 1000000000;
    until.tv_nsec = (until.tv_nsec + 30000000) % 1000000000;
    EXPECT("clock_nanosleep", 0.028,
           clock_nanosleep(CLOCK_REALTIME, TIMER_ABSTIME, &until, NULL) == 0);
  }
  return unused;
}
static void *receives(void *unused) {
  const struct timeval time = {0, 30000};
  char byte;
  setsockopt(pairs[0], SOL_SOCKET, SO_RCVTIMEO, &time, sizeof time);
  while (!stop) {
    EXPECT("recv", 0.03, recv(pairs[0], &byte, 1, 0) < 0 && errno == EAGAIN);
    EXPECT("read", 0.03, read(pairs[0], &byte, 1) < 0 && errno == EAGAIN);
  }
  return unused;
}
static void *waits(void *unused) {
  sem_t sem;
  sigset_t set;
  sem_init(&sem, 0, 0);
  sigemptyset(&set);
  sigaddset(&set, SIGUSR2);
  pthread_sigmask(SIG_BLOCK, &set, NULL);
  while (!stop) {
    const struct timespec time = {0, 30000000};
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_sec += (until.tv_nsec + 30000000) / 1000000000;
    until.tv_nsec = (until.tv_nsec + 30000000) % 1000000000;
    EXPECT("sem_timedwait", 0.028,
           sem_timedwait(&sem, &until) < 0 && errno == ETIMEDOUT);
    EXPECT("sigtimedwait", 0.03,
           sigtimedwait(&set, NULL, &time) < 0 && errno == EAGAIN);
  }
  sem_destroy(&sem);
  return unused;
}

/* A signal of the program ends a wait, whatever stops came before. */
static _Atomic int handled, asleep;
static void onSignal(int signal) { handled = signal; }
static void *interrupted(void *unused) {
  asleep = 1;
  if (poll(NULL, 0, 60000) != -1 || errno != EINTR || handled != SIGUSR1) {
    printf("poll was not interrupted: %d\n", errno);
    ++wrong;
  }
  return unused;
}
static void *paused(void *unused) {
  asleep = 1;
  if (pause() != -1 || errno != EINTR || handled != SIGUSR1) {
    printf("pause was not interrupted: %d\n", errno);
    ++wrong;
  }
  return unused;
}
static _Atomic int cleaned;
static void clean(void *unused) {
  (void)unused;
  cleaned = 1;
}
static void *canceled(void *unused) {
  pthread_cleanup_push(clean, NULL);
  asleep = 1;
  poll(NULL, 0, 60000);
  sleep(60);
  pthread_cleanup_pop(0);
  return unused;
}

/* Blocks, released: a sweep every few milliseconds. */
static void churn(double seconds) {
  const double until = now() + seconds;
  while (now() < until)
    for (int i = 0; i < 1000; ++i) {
      char *volatile p = malloc(4096);
      if (p != NULL)
        p[i] = 1;
      free(p);
    }
}

int main(void) {
  void *(*const all[])(void *) = {polls,  selects,  epolls,
                                  sleeps, receives, waits};
  enum { Count = sizeof all / sizeof *all };
  pthread_t threads[Count];
  struct sigaction action = {.sa_handler = onSignal};
  socketpair(AF_UNIX, SOCK_STREAM, 0, pairs);
  for (int i = 0; i < Count; ++i)
    pthread_create(&threads[i], NULL, all[i], NULL);
  churn(1.5);
  stop = 1;
  for (int i = 0; i < Count; ++i)
    pthread_join(threads[i], NULL);

  sigaction(SIGUSR1, &action, NULL);
  void *(*const signaled[])(void *) = {interrupted, paused};
  for (int i = 0; i < 2; ++i) {
    asleep = handled = 0;
    pthread_create(&threads[0], NULL, signaled[i], NULL);
    while (!asleep)
      churn(0.001);
    churn(0.2);
    pthread_kill(threads[0], SIGUSR1);
    churn(0.05);
    pthread_join(threads[0], NULL);
  }

  void *result = NULL;
  asleep = 0;
  pthread_create(&threads[0], NULL, canceled, NULL);
  while (!asleep)
    churn(0.001);
  churn(0.2);
  pthread_cancel(threads[0]);
  churn(0.05);
  pthread_join(threads[0], &result);
  if (result != PTHREAD_CANCELED || !cleaned)
    printf("the thread was not canceled\n"), ++wrong;
  if (!wrong)
    puts("every wait went on");
  return wrong != 0;
}
