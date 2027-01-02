// Topics in segments, consumer groups, and a compaction that unlinks empty
// segments.
// RUN: %convert %s
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Record {
  uint64_t offset;
  char *key;
  char *value;
} Record;

typedef struct Segment {
  struct Segment *next;
  uint64_t base;
  size_t used;
  Record records[4];
} Segment;

typedef struct Group {
  struct Group *next;
  char *name;
  uint64_t offset;
} Group;

typedef struct Topic {
  struct Topic *next;
  char *name;
  Segment *first;
  Segment *last;
  Group *groups;
  uint64_t end;
} Topic;

typedef struct Log {
  Topic *topics;
  size_t compactions;
} Log;

typedef bool (*Handler)(void *context, const char *topic, const Record *record);

static char *text_copy(const char *text) {
  if (text == NULL)
    return NULL;
  size_t size = strlen(text) + 1;
  char *copy = malloc(size);
  if (copy != NULL)
    memcpy(copy, text, size);
  return copy;
}

static Topic *log_topic(Log *log, const char *name, bool create) {
  Topic *topic = log->topics;
  while (topic != NULL && strcmp(topic->name, name) != 0)
    topic = topic->next;
  if (topic != NULL || !create)
    return topic;
  topic = calloc(1, sizeof *topic);
  if (topic == NULL)
    return NULL;
  topic->name = text_copy(name);
  if (topic->name == NULL) {
    free(topic);
    return NULL;
  }
  topic->next = log->topics;
  log->topics = topic;
  return topic;
}

static Segment *segment_new(uint64_t base) {
  Segment *segment = calloc(1, sizeof *segment);
  if (segment != NULL)
    segment->base = base;
  return segment;
}

static bool log_append(Log *log, const char *name, const char *key,
                       const char *value) {
  Topic *topic = log_topic(log, name, true);
  if (topic == NULL)
    return false;
  size_t capacity =
      sizeof topic->last->records / sizeof topic->last->records[0];
  if (topic->last == NULL || topic->last->used == capacity) {
    Segment *segment = segment_new(topic->end);
    if (segment == NULL)
      return false;
    if (topic->last == NULL)
      topic->first = segment;
    else
      topic->last->next = segment;
    topic->last = segment;
  }
  Segment *segment = topic->last;
  Record *record = &segment->records[segment->used];
  record->key = text_copy(key);
  record->value = text_copy(value);
  record->offset = topic->end++;
  segment->used++;
  return true;
}

static Group *topic_group(Topic *topic, const char *name) {
  for (Group *g = topic->groups; g != NULL; g = g->next)
    if (strcmp(g->name, name) == 0)
      return g;
  Group *g = malloc(sizeof *g);
  if (g == NULL)
    return NULL;
  *g = (Group){.next = topic->groups, .name = text_copy(name), .offset = 0};
  topic->groups = g;
  return g;
}

static size_t log_poll(Log *log, const char *name, const char *group_name,
                       size_t most, Handler handler, void *context) {
  Topic *topic = log_topic(log, name, false);
  if (topic == NULL)
    return 0;
  Group *group = topic_group(topic, group_name);
  if (group == NULL)
    return 0;
  size_t handled = 0;
  for (const Segment *s = topic->first; s != NULL && handled < most;
       s = s->next) {
    for (size_t i = 0; i < s->used && handled < most; i++) {
      const Record *record = &s->records[i];
      if (record->offset < group->offset)
        continue;
      if (!handler(context, topic->name, record))
        return handled;
      group->offset = record->offset + 1;
      handled++;
    }
  }
  return handled;
}

static bool newer_exists(const Segment *from, size_t index, const char *key) {
  for (const Segment *s = from; s != NULL; s = s->next, index = 0)
    for (size_t i = index; i < s->used; i++)
      if (s->records[i].key != NULL && strcmp(s->records[i].key, key) == 0)
        return true;
  return false;
}

static size_t log_compact(Log *log, const char *name) {
  Topic *topic = log_topic(log, name, false);
  if (topic == NULL)
    return 0;
  size_t dropped = 0;
  for (Segment *s = topic->first; s != NULL; s = s->next) {
    size_t kept = 0;
    for (size_t i = 0; i < s->used; i++) {
      Record *r = &s->records[i];
      if (r->key != NULL && newer_exists(s, i + 1, r->key)) {
        free(r->key);
        free(r->value);
        *r = (Record){0};
        dropped++;
        continue;
      }
      if (kept != i) {
        s->records[kept] = *r;
        *r = (Record){0};
      }
      kept++;
    }
    s->used = kept;
  }
  Segment **at = &topic->first;
  Segment *last = NULL;
  while (*at != NULL) {
    Segment *s = *at;
    if (s->used == 0) {
      *at = s->next;
      free(s);
    } else {
      last = s;
      at = &s->next;
    }
  }
  topic->last = last;
  log->compactions++;
  return dropped;
}

static void log_free(Log *log) {
  while (log->topics != NULL) {
    Topic *topic = log->topics;
    log->topics = topic->next;
    while (topic->first != NULL) {
      Segment *s = topic->first;
      topic->first = s->next;
      for (size_t i = 0; i < s->used; i++) {
        free(s->records[i].key);
        free(s->records[i].value);
      }
      free(s);
    }
    while (topic->groups != NULL) {
      Group *g = topic->groups;
      topic->groups = g->next;
      free(g->name);
      free(g);
    }
    free(topic->name);
    free(topic);
  }
}

struct totals {
  int seen;
  int bytes;
  int stop_after;
};

static bool count_record(void *context, const char *topic,
                         const Record *record) {
  struct totals *totals = context;
  if (totals->seen == totals->stop_after)
    return false;
  totals->seen++;
  totals->bytes += record->value != NULL ? (int)strlen(record->value) : 0;
  printf("  %s@%" PRIu64 " %s=%s\n", topic, record->offset,
         record->key != NULL ? record->key : "-",
         record->value != NULL ? record->value : "(deleted)");
  return true;
}

int main(void) {
  Log log = {0};
  const char *keys[] = {"a", "b", NULL, "c", "a", "b",
                        "d", "a", NULL, "e", "e"};
  char value[24];
  for (size_t i = 0; i < sizeof keys / sizeof *keys; i++) {
    snprintf(value, sizeof value, "v%zu", i);
    log_append(&log, i % 5 == 4 ? "other" : "main", keys[i],
               i == 6 ? NULL : value);
  }
  struct totals one = {.stop_after = 100}, two = {.stop_after = 2};
  printf("polled %zu\n", log_poll(&log, "main", "one", 3, count_record, &one));
  printf("polled %zu\n", log_poll(&log, "main", "two", 10, count_record, &two));
  printf("dropped %zu\n", log_compact(&log, "main"));
  printf("polled %zu\n",
         log_poll(&log, "main", "one", 100, count_record, &one));
  two.stop_after = 100;
  printf("polled %zu\n",
         log_poll(&log, "main", "two", 100, count_record, &two));
  log_append(&log, "main", "f", "last");
  printf("polled %zu, none %zu\n",
         log_poll(&log, "main", "one", 100, count_record, &one),
         log_poll(&log, "nope", "one", 1, count_record, &one));
  printf("one: %d records, %d bytes; two: %d, %d; %zu compactions\n", one.seen,
         one.bytes, two.seen, two.bytes, log.compactions);
  log_free(&log);
}
