// Jobs that depend on each other, run through a pointer to a function that
// is given the scheduler and the job in it.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
  JOB_WAITING,
  JOB_READY,
  JOB_RUNNING,
  JOB_DONE,
  JOB_FAILED
} JobState;
typedef struct Job Job;
typedef struct Scheduler Scheduler;
typedef bool (*JobFn)(Scheduler *s, Job *self, void *arg);

struct Job {
  char *name;
  JobFn run;
  void *arg;
  JobState state;
  int priority, attempts, max_attempts;
  Job **deps;
  size_t ndeps, capdeps;
  Job *next;
};
struct Scheduler {
  Job *jobs, *last;
  char **log;
  size_t nlog, caplog;
  int tick;
};

static char *copy_string(const char *s) {
  size_t n = strlen(s) + 1;
  char *out = malloc(n);
  if (out)
    memcpy(out, s, n);
  return out;
}
static bool log_line(Scheduler *s, const char *what, const char *name) {
  char buf[128];
  snprintf(buf, sizeof buf, "[%d] %s %s", s->tick, what, name);
  if (s->nlog == s->caplog) {
    size_t cap = s->caplog ? s->caplog * 2 : 4;
    char **grown = realloc(s->log, cap * sizeof *grown);
    if (!grown)
      return false;
    s->log = grown;
    s->caplog = cap;
  }
  char *line = copy_string(buf);
  if (!line)
    return false;
  s->log[s->nlog++] = line;
  return true;
}
static Job *scheduler_add(Scheduler *s, const char *name, int priority,
                          JobFn run, void *arg) {
  Job *j = calloc(1, sizeof *j);
  if (!j)
    return NULL;
  j->name = copy_string(name);
  if (!j->name) {
    free(j);
    return NULL;
  }
  j->run = run;
  j->arg = arg;
  j->priority = priority;
  j->max_attempts = 3;
  if (s->last)
    s->last->next = j;
  else
    s->jobs = j;
  s->last = j;
  return j;
}
static bool job_depends(Job *j, Job *on) {
  for (size_t i = 0; i < j->ndeps; i++)
    if (j->deps[i] == on)
      return true;
  if (j->ndeps == j->capdeps) {
    size_t cap = j->capdeps ? 2 * j->capdeps : 2;
    Job **grown = realloc(j->deps, cap * sizeof(Job *));
    if (!grown)
      return false;
    j->deps = grown;
    j->capdeps = cap;
  }
  j->deps[j->ndeps++] = on;
  return true;
}
static Job *find(Scheduler *s, const char *name) {
  for (Job *j = s->jobs; j; j = j->next)
    if (strcmp(j->name, name) == 0)
      return j;
  return NULL;
}
static bool is_ready(const Job *j) {
  if (j->state != JOB_WAITING)
    return false;
  for (size_t i = 0; i < j->ndeps; i++)
    if (j->deps[i]->state != JOB_DONE)
      return false;
  return true;
}
static Job *pick(Scheduler *s) {
  Job *best = NULL;
  for (Job *j = s->jobs; j; j = j->next) {
    if (!is_ready(j))
      continue;
    if (!best || j->priority > best->priority)
      best = j;
  }
  return best;
}
static int run_all(Scheduler *s) {
  int done = 0;
  for (Job *j; (j = pick(s)) != NULL; s->tick++) {
    j->state = JOB_RUNNING;
    j->attempts++;
    log_line(s, "run", j->name);
    if (j->run(s, j, j->arg)) {
      j->state = JOB_DONE;
      done++;
      log_line(s, "done", j->name);
    } else if (j->attempts >= j->max_attempts) {
      j->state = JOB_FAILED;
      log_line(s, "failed", j->name);
    } else {
      j->state = JOB_WAITING;
      j->priority--;
    }
  }
  return done;
}
static size_t remove_finished(Scheduler *s) {
  size_t removed = 0;
  Job **link = &s->jobs;
  s->last = NULL;
  while (*link) {
    Job *j = *link;
    bool needed = false;
    for (Job *o = s->jobs; o && !needed; o = o->next)
      for (size_t i = 0; i < o->ndeps; i++)
        if (o->deps[i] == j && o->state != JOB_DONE)
          needed = true;
    if (j->state == JOB_DONE && !needed) {
      for (Job *o = s->jobs; o; o = o->next) {
        size_t k = 0;
        for (size_t i = 0; i < o->ndeps; i++)
          if (o->deps[i] != j)
            o->deps[k++] = o->deps[i];
        o->ndeps = k;
      }
      *link = j->next;
      free(j->deps);
      free(j->name);
      free(j);
      removed++;
    } else {
      s->last = j;
      link = &j->next;
    }
  }
  return removed;
}
static void scheduler_free(Scheduler *s) {
  Job *j = s->jobs;
  while (j) {
    Job *next = j->next;
    free(j->deps);
    free(j->name);
    free(j);
    j = next;
  }
  for (size_t i = 0; i < s->nlog; i++)
    free(s->log[i]);
  free(s->log);
  memset(s, 0, sizeof *s);
}

static bool count_up(Scheduler *s, Job *self, void *arg) {
  (void)s;
  (void)self;
  int *n = arg;
  ++*n;
  return true;
}
static bool flaky(Scheduler *s, Job *self, void *arg) {
  (void)s;
  int *n = arg;
  *n += 10;
  return self->attempts >= 2;
}
static bool spawns(Scheduler *s, Job *self, void *arg) {
  Job *child = scheduler_add(s, "child", self->priority + 1, count_up, arg);
  return child != NULL && job_depends(child, self);
}
static bool never(Scheduler *s, Job *self, void *arg) {
  (void)s;
  (void)self;
  (void)arg;
  return false;
}
int main(void) {
  Scheduler s = {0};
  int counter = 0;
  Job *fetch = scheduler_add(&s, "fetch", 1, flaky, &counter);
  Job *build = scheduler_add(&s, "build", 5, count_up, &counter);
  Job *test = scheduler_add(&s, "test", 9, spawns, &counter);
  Job *ship = scheduler_add(&s, "ship", 2, never, NULL);
  if (!fetch || !build || !test || !ship) {
    scheduler_free(&s);
    return 1;
  }
  job_depends(build, fetch);
  job_depends(test, build);
  job_depends(ship, test);
  job_depends(ship, build);
  int done = run_all(&s);
  printf("done %d counter %d\n", done, counter);
  for (size_t i = 0; i < s.nlog; i++)
    puts(s.log[i]);
  printf("removed %zu\n", remove_finished(&s));
  Job *left = find(&s, "ship");
  printf("ship %s, deps %zu\n", left ? "kept" : "gone", left ? left->ndeps : 0);
  for (Job *j = s.jobs; j; j = j->next)
    printf("left %s %d\n", j->name, j->state);
  scheduler_free(&s);
  return 0;
}
