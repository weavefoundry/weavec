// RFC 0067 §5: the parts of one array that threads are given are compared when
// each starts, and when a function is given one while threads run.
//
// RUN: %weavec_cc -std=gnu23 -g -O2 -fweavec-safe %s -o %t -lpthread
// RUN: %t | FileCheck %s --check-prefix=APART
// RUN: %weavec_cc -std=gnu23 -g -O0 -fweavec-safe %s -o %t0 -lpthread
// RUN: %t0 | FileCheck %s --check-prefix=APART
// RUN: %weavec_cc -std=gnu23 -g -O1 -fweavec-safe -fweavec-safe-checks=full %s -o %t1 -lpthread
// RUN: %t1 | FileCheck %s --check-prefix=APART
// RUN: not --crash %t threads 2>&1 | FileCheck %s --check-prefix=THREADS
// RUN: not --crash %t0 threads 2>&1 | FileCheck %s --check-prefix=THREADS
// RUN: not --crash %t1 threads 2>&1 | FileCheck %s --check-prefix=THREADS
// RUN: not --crash %t called 2>&1 | FileCheck %s --check-prefix=CALLED
// RUN: not --crash %t read 2>&1 | FileCheck %s --check-prefix=READ
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <weavec.h>

struct part {
  const int *WEAVEC_BORROWED WEAVEC_COUNTED_BY(n) in;
  int *WEAVEC_BORROWED WEAVEC_ENDED_BY(end) out;
  int *WEAVEC_BORROWED WEAVEC_COUNTED_BY(0) end;
  unsigned short n;
};

static void *copy(void *given) {
  struct part *part = given;
  int i = 0;
  for (int *at = part->out; at < part->end; at++, i++)
    *at = 2 * part->in[i];
  return NULL;
}

// Each half may start more: their parts are inside this one's.
struct range {
  int *WEAVEC_BORROWED WEAVEC_COUNTED_BY(n) data;
  int n;
};
static void *fill(void *given) {
  struct range *range = given;
  if (range->n < 8) {
    for (int i = 0; i < range->n; i++)
      range->data[i] = range->n;
    return NULL;
  }
  struct range left = {range->data, range->n / 2};
  struct range right = {range->data + range->n / 2, range->n - range->n / 2};
  pthread_t thread;
  if (pthread_create(&thread, NULL, fill, &left) != 0)
    return NULL;
  fill(&right);
  pthread_join(thread, NULL);
  return NULL;
}

int main(int argc, char **argv) {
  const char *how = argc > 1 ? argv[1] : "";
  static int in[90];
  static int out[90];
  for (int i = 0; i < 90; i++)
    in[i] = i;
  struct part parts[3];
  pthread_t threads[3];
  int started = 0;
  for (int i = 0; i < 3; i++) {
    int *to = out + (strcmp(how, "threads") == 0 ? 29 : 30) * i;
    parts[i] = (struct part){in, to, to + 30, 30};
    // THREADS: weavec: overlap-while-shared at {{.*}}.c:[[#@LINE+1]]:[[#]]: 'out' reaches into what another thread was given as 'out'
    if (pthread_create(&threads[i], NULL, copy, &parts[i]) != 0)
      break;
    started++;
  }
  if (strcmp(how, "called") == 0) {
    struct range range = {out + 80, 10};
    // CALLED: weavec: overlap-while-shared at {{.*}}.c:[[#@LINE+1]]:[[#]]: 'data' reaches into what another thread was given as 'out'
    fill(&range);
  }
  if (strcmp(how, "read") == 0) {
    struct range range = {in + 29, 1};
    // READ: weavec: overlap-while-shared at {{.*}}.c:[[#@LINE+1]]:[[#]]: 'data' reaches into what another thread was given as 'in'
    fill(&range);
  }
  for (int i = 0; i < started; i++)
    pthread_join(threads[i], NULL);
  int sum = 0;
  for (int i = 0; i < 90; i++)
    sum += out[i];
  struct range all = {out, 90};
  fill(&all);
  // APART: 2610 6
  printf("%d %d\n", sum, out[89]);
}
