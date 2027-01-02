// Lines that a thread writes (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
enum level { DEBUG, INFO, ERROR };
static struct { pthread_mutex_t lock; FILE *out; enum level level; unsigned lines; char last[128]; } logger = { .lock = PTHREAD_MUTEX_INITIALIZER, .level = INFO };
static const char *const level_names[] = { "debug", "info", "error" };
__attribute__((format(printf, 2, 3))) static void log_line(enum level level, const char *format, ...) {
  pthread_mutex_lock(&logger.lock);
  if (level >= logger.level) {
    FILE *out = logger.out != NULL ? logger.out : stdout;
    va_list args;
    va_start(args, format);
    vsnprintf(logger.last, sizeof logger.last, format, args);
    va_end(args);
    fprintf(out, "%s: %s\n", level_names[level], logger.last);
    logger.lines++;
  }
  pthread_mutex_unlock(&logger.lock);
}
static void log_level(enum level level) {
  pthread_mutex_lock(&logger.lock); logger.level = level; pthread_mutex_unlock(&logger.lock);
}
static void *work(void *arg) {
  const int *id = arg;
  for (int i = 0; i < 3; i++) log_line(INFO, "worker %d", *id);
  log_line(DEBUG, "not shown");
  return NULL;
}
int main(void) {
  int ids[2] = {1, 1};
  pthread_t threads[2];
  log_level(INFO);
  int n = 0;
  for (int i = 0; i < 2; i++) { if (pthread_create(&threads[i], NULL, work, &ids[i]) != 0) break; n++; }
  for (int i = 0; i < n; i++) pthread_join(threads[i], NULL);
  pthread_mutex_lock(&logger.lock);
  printf("%u\n", logger.lines);
  pthread_mutex_unlock(&logger.lock);
  return 0;
}
