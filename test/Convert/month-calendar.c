// A calendar with recurring events, exceptions and a month view.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Date {
  int y, m, d;
} Date;
typedef enum { ONCE, DAILY, WEEKLY, MONTHLY } Repeat;

typedef struct Event Event;
struct Event {
  char *title;
  char **guests; // NULL-terminated, or NULL
  long first;
  Repeat repeat;
  int every;
  long *skips;
  int nskips;
  Event *next;
};

typedef struct Occurrence {
  long day;
  const Event *event;
} Occurrence;

typedef struct Calendar {
  Event *events;
  int count;
} Calendar;

static long days(Date t) {
  int y = t.m <= 2 ? t.y - 1 : t.y;
  long era = y / 400;
  long yoe = y - era * 400;
  long doy = (153 * (t.m + (t.m > 2 ? -3 : 9)) + 2) / 5 + t.d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy;
}
static Date date(long n) {
  long era = n / 146097, doe = n - era * 146097;
  long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int mp = (int)((5 * doy + 2) / 153);
  Date t = {(int)(yoe + era * 400), mp + (mp < 10 ? 3 : -9),
            (int)(doy - (153 * mp + 2) / 5) + 1};
  if (t.m <= 2)
    t.y++;
  return t;
}

static char **split(const char *list) {
  size_t n = 1;
  for (const char *p = list; *p; p++)
    n += *p == ',';
  char **names = calloc(n + 1, sizeof *names);
  if (!names)
    return NULL;
  size_t at = 0;
  while (*list) {
    size_t len = strcspn(list, ",");
    names[at] = strndup(list, len);
    if (!names[at])
      break;
    at++;
    list += len;
    if (*list == ',')
      list++;
  }
  return names;
}

static void event_free(Event *e) {
  if (!e)
    return;
  if (e->guests)
    for (char **g = e->guests; *g; g++)
      free(*g);
  free(e->guests);
  free(e->skips);
  free(e->title);
  free(e);
}

static Event *event_new(const char *title, Date at, Repeat repeat, int every) {
  Event *e = calloc(1, sizeof *e);
  if (!e)
    return NULL;
  e->title = strdup(title);
  if (!e->title) {
    free(e);
    return NULL;
  }
  e->first = days(at);
  e->repeat = repeat;
  e->every = every > 0 ? every : 1;
  return e;
}

static Event *calendar_add(Calendar *c, Event *e) {
  Event **at = &c->events;
  while (*at && (*at)->first <= e->first)
    at = &(*at)->next;
  e->next = *at;
  *at = e;
  c->count++;
  return e;
}

static bool event_skip(Event *e, Date t) {
  long *more = realloc(e->skips, (size_t)(e->nskips + 1) * sizeof *more);
  if (!more)
    return false;
  e->skips = more;
  more[e->nskips++] = days(t);
  return true;
}

static bool falls(const Event *e, long day) {
  if (day < e->first)
    return false;
  for (int i = 0; i < e->nskips; i++)
    if (e->skips[i] == day)
      return false;
  long since = day - e->first;
  switch (e->repeat) {
  case ONCE:
    return since == 0;
  case DAILY:
    return since % e->every == 0;
  case WEEKLY:
    return since % (7L * e->every) == 0;
  case MONTHLY: {
    Date a = date(e->first), b = date(day);
    return a.d == b.d && ((b.y - a.y) * 12 + b.m - a.m) % e->every == 0;
  }
  }
  return false;
}

static int by_day(const void *a, const void *b) {
  const Occurrence *x = a, *y = b;
  if (x->day != y->day)
    return x->day < y->day ? -1 : 1;
  return strcmp(x->event->title, y->event->title);
}

static Occurrence *expand(const Calendar *c, long from, long to,
                          size_t *count) {
  Occurrence *all = NULL;
  size_t n = 0, cap = 0;
  for (const Event *e = c->events; e; e = e->next)
    for (long day = from; day <= to; day++) {
      if (!falls(e, day))
        continue;
      if (n == cap) {
        cap = cap ? cap * 2 : 4;
        Occurrence *more = realloc(all, cap * sizeof *all);
        if (!more) {
          free(all);
          *count = 0;
          return NULL;
        }
        all = more;
      }
      all[n++] = (Occurrence){day, e};
    }
  if (n)
    qsort(all, n, sizeof *all, by_day);
  *count = n;
  return all;
}

static int calendar_remove(Calendar *c, const char *title) {
  int removed = 0;
  for (Event **at = &c->events; *at;) {
    Event *e = *at;
    if (strcmp(e->title, title) == 0) {
      *at = e->next;
      event_free(e);
      removed++;
      c->count--;
    } else {
      at = &e->next;
    }
  }
  return removed;
}

// Merges `from` into `to`; `from` is empty afterwards.
static void calendar_merge(Calendar *to, Calendar *from) {
  while (from->events) {
    Event *e = from->events;
    from->events = e->next;
    e->next = NULL;
    calendar_add(to, e);
  }
  from->count = 0;
}

static void calendar_free(Calendar *c) {
  while (c->events) {
    Event *e = c->events;
    c->events = e->next;
    event_free(e);
  }
}

static const char *const names[] = {"Wed", "Thu", "Fri", "Sat",
                                    "Sun", "Mon", "Tue"};

static void show(const Calendar *c, Date from, int n) {
  size_t count;
  Occurrence *all = expand(c, days(from), days(from) + n - 1, &count);
  for (size_t i = 0; i < count; i++) {
    Date t = date(all[i].day);
    printf("%s %04d-%02d-%02d %s", names[all[i].day % 7], t.y, t.m, t.d,
           all[i].event->title);
    if (all[i].event->guests)
      for (char *const *g = all[i].event->guests; *g; g++)
        printf("%s%s", g == all[i].event->guests ? " with " : ", ", *g);
    printf("\n");
  }
  free(all);
}

int main(void) {
  Calendar work = {0}, home = {0};
  Event *standup =
      calendar_add(&work, event_new("standup", (Date){2024, 2, 26}, DAILY, 1));
  event_skip(standup, (Date){2024, 3, 2});
  event_skip(standup, (Date){2024, 3, 3});
  Event *review =
      calendar_add(&work, event_new("review", (Date){2024, 2, 29}, WEEKLY, 2));
  review->guests = split("ann,bob,cid");
  calendar_add(&home, event_new("rent", (Date){2023, 12, 1}, MONTHLY, 1));
  Event *trip = event_new("trip", (Date){2024, 3, 2}, ONCE, 0);
  trip->guests = split("dee");
  calendar_add(&home, trip);
  show(&work, (Date){2024, 2, 28}, 5);
  calendar_merge(&work, &home);
  printf("%d events, %d left\n", work.count, home.count);
  show(&work, (Date){2024, 3, 1}, 4);
  printf("removed %d %d\n", calendar_remove(&work, "standup"),
         calendar_remove(&work, "nothing"));
  show(&work, (Date){2024, 2, 20}, 30);
  calendar_free(&home);
  calendar_free(&work);
  return 0;
}
