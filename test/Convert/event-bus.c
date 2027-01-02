// A bus of events: subscriptions with callbacks and their data.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void (*handler_fn)(void *user, const char *topic, int value);

struct subscription {
  int id;
  char *topic;
  handler_fn handler;
  void *user;
  struct subscription *next;
};

struct bus {
  struct subscription *subscriptions;
  int next_id;
  int published;
};

struct bus *bus_create(void) {
  struct bus *bus = calloc(1, sizeof(struct bus));
  if (bus)
    bus->next_id = 1;
  return bus;
}

int bus_subscribe(struct bus *bus, const char *topic, handler_fn handler,
                  void *user) {
  struct subscription *sub = malloc(sizeof(*sub));
  if (!sub)
    return -1;
  sub->topic = strdup(topic);
  if (!sub->topic) {
    free(sub);
    return -1;
  }
  sub->id = bus->next_id++;
  sub->handler = handler;
  sub->user = user;
  sub->next = NULL;
  struct subscription **tail = &bus->subscriptions;
  while (*tail)
    tail = &(*tail)->next;
  *tail = sub;
  return sub->id;
}

int bus_unsubscribe(struct bus *bus, int id) {
  struct subscription **link = &bus->subscriptions;
  while (*link) {
    struct subscription *sub = *link;
    if (sub->id == id) {
      *link = sub->next;
      free(sub->topic);
      free(sub);
      return 0;
    }
    link = &sub->next;
  }
  return -1;
}

int bus_publish(struct bus *bus, const char *topic, int value) {
  int delivered = 0;
  for (struct subscription *sub = bus->subscriptions; sub; sub = sub->next) {
    if (strcmp(sub->topic, topic) == 0) {
      sub->handler(sub->user, topic, value);
      delivered++;
    }
  }
  bus->published++;
  return delivered;
}

void bus_destroy(struct bus *bus) {
  if (!bus)
    return;
  struct subscription *sub = bus->subscriptions;
  while (sub) {
    struct subscription *next = sub->next;
    free(sub->topic);
    free(sub);
    sub = next;
  }
  free(bus);
}

struct counter {
  int total;
  int calls;
};

static void on_count(void *user, const char *topic, int value) {
  struct counter *counter = user;
  (void)topic;
  counter->total += value;
  counter->calls++;
}

static void on_print(void *user, const char *topic, int value) {
  const char *prefix = user;
  printf("%s%s=%d\n", prefix, topic, value);
}

int main(void) {
  struct bus *bus = bus_create();
  if (!bus)
    return 1;
  static struct counter counter;
  static char prefix[] = "> ";
  int a = bus_subscribe(bus, "temp", on_count, &counter);
  int b = bus_subscribe(bus, "temp", on_print, prefix);
  bus_subscribe(bus, "wind", on_count, &counter);
  bus_publish(bus, "temp", 20);
  bus_publish(bus, "wind", 5);
  bus_unsubscribe(bus, b);
  bus_publish(bus, "temp", 22);
  printf("%d %d %d\n", counter.total, counter.calls, bus->published);
  if (bus_unsubscribe(bus, a) != 0 || bus_unsubscribe(bus, 99) != -1)
    printf("bad\n");
  bus_destroy(bus);
  return 0;
}
