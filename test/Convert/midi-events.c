// Tracks of events that are read, merged and written.
// RUN: %convert %s
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct event {
  uint32_t tick;
  enum { NOTE_ON, NOTE_OFF, TEXT } kind;
  union {
    struct {
      uint8_t key, velocity;
    } note;
    char *text;
  };
  struct event *next;
};

struct track {
  char name[16];
  struct event *first, *last;
  struct track *next;
};

struct song {
  struct track *tracks;
  int division;
};

struct buffer {
  uint8_t *data;
  size_t len, cap;
};

static void put(struct buffer *b, uint8_t byte) {
  if (b->len == b->cap) {
    size_t cap = b->cap ? 2 * b->cap : 32;
    uint8_t *data = realloc(b->data, cap);
    if (!data)
      abort();
    b->data = data;
    b->cap = cap;
  }
  b->data[b->len++] = byte;
}
static void put_var(struct buffer *b, uint32_t v) {
  uint8_t bytes[5];
  int n = 0;
  do {
    bytes[n++] = v & 0x7f;
    v >>= 7;
  } while (v);
  while (n--)
    put(b, (uint8_t)(bytes[n] | (n ? 0x80 : 0)));
}

static struct event *event_new(uint32_t tick, int kind) {
  struct event *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->tick = tick;
  e->kind = kind;
  return e;
}
static void event_free(struct event *e) {
  if (e->kind == TEXT)
    free(e->text);
  free(e);
}

static void track_add(struct track *t, struct event *e) {
  if (!t->last || t->last->tick <= e->tick) { // usually at the end
    if (t->last)
      t->last->next = e;
    else
      t->first = e;
    t->last = e;
    return;
  }
  struct event **at = &t->first;
  while (*at && (*at)->tick <= e->tick)
    at = &(*at)->next;
  e->next = *at;
  *at = e;
}

static struct track *song_track(struct song *s, const char *name) {
  struct track *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  snprintf(t->name, sizeof t->name, "%s", name);
  struct track **at = &s->tracks;
  while (*at)
    at = &(*at)->next;
  *at = t;
  return t;
}

static void note(struct track *t, uint32_t tick, uint32_t length, uint8_t key) {
  struct event *on = event_new(tick, NOTE_ON),
               *off = event_new(tick + length, NOTE_OFF);
  on->note.key = off->note.key = key;
  on->note.velocity = 100;
  track_add(t, on);
  track_add(t, off);
}
static void text(struct track *t, uint32_t tick, const char *words) {
  struct event *e = event_new(tick, TEXT);
  e->text = strdup(words);
  track_add(t, e);
}

static void song_free(struct song *s) {
  for (struct track *t = s->tracks, *next; t; t = next) {
    next = t->next;
    for (struct event *e = t->first, *after; e; e = after) {
      after = e->next;
      event_free(e);
    }
    free(t);
  }
  s->tracks = NULL;
}

static void track_write(const struct track *t, struct buffer *out) {
  uint32_t now = 0;
  for (const char *c = t->name; *c; c++)
    put(out, (uint8_t)*c);
  put(out, 0);
  for (const struct event *e = t->first; e; e = e->next) {
    put_var(out, e->tick - now);
    now = e->tick;
    switch (e->kind) {
    case NOTE_ON:
      put(out, 0x90);
      put(out, e->note.key);
      put(out, e->note.velocity);
      break;
    case NOTE_OFF:
      put(out, 0x80);
      put(out, e->note.key);
      break;
    case TEXT:
      put(out, 0xff);
      put_var(out, (uint32_t)strlen(e->text));
      for (const char *c = e->text; *c; c++)
        put(out, (uint8_t)*c);
      break;
    }
  }
  put(out, 0);
  put(out, 0);
}

struct reader {
  const uint8_t *at, *end;
  bool bad;
};
static uint8_t get(struct reader *r) {
  if (r->at == r->end) {
    r->bad = true;
    return 0;
  }
  return *r->at++;
}
static uint32_t get_var(struct reader *r) {
  uint32_t v = 0;
  for (int i = 0; i < 5; i++) {
    uint8_t b = get(r);
    v = v << 7 | (b & 0x7f);
    if (!(b & 0x80))
      return v;
  }
  r->bad = true;
  return 0;
}

static bool track_read(struct song *s, struct reader *r) {
  char name[16];
  size_t n = 0;
  for (uint8_t c; (c = get(r)) != 0;) {
    if (n + 1 == sizeof name)
      return false;
    name[n++] = (char)c;
  }
  name[n] = '\0';
  if (r->bad)
    return false;
  struct track *t = song_track(s, name);
  uint32_t now = 0;
  while (!r->bad) {
    now += get_var(r);
    uint8_t status = get(r);
    if (status == 0)
      return !r->bad;
    if (status == 0x90 || status == 0x80) {
      struct event *e = event_new(now, status == 0x90 ? NOTE_ON : NOTE_OFF);
      e->note.key = get(r);
      if (e->kind == NOTE_ON)
        e->note.velocity = get(r);
      track_add(t, e);
    } else if (status == 0xff) {
      uint32_t length = get_var(r);
      if (length > (size_t)(r->end - r->at))
        return false;
      char *words = malloc(length + 1);
      if (!words)
        abort();
      memcpy(words, r->at, length);
      words[length] = '\0';
      r->at += length;
      struct event *e = event_new(now, TEXT);
      e->text = words;
      track_add(t, e);
    } else {
      return false;
    }
  }
  return false;
}

// Moves the events of every track into the first one.
static void song_flatten(struct song *s) {
  struct track *into = s->tracks;
  if (!into)
    return;
  while (into->next) {
    struct track *t = into->next;
    into->next = t->next;
    while (t->first) {
      struct event *e = t->first;
      t->first = e->next;
      e->next = NULL;
      track_add(into, e);
    }
    free(t);
  }
}

static void song_print(const struct song *s) {
  for (const struct track *t = s->tracks; t; t = t->next) {
    printf("%s:", t->name);
    for (const struct event *e = t->first; e; e = e->next) {
      if (e->kind == TEXT)
        printf(" %u\"%s\"", e->tick, e->text);
      else
        printf(" %u%c%d", e->tick, e->kind == NOTE_ON ? '+' : '-', e->note.key);
    }
    printf("\n");
  }
}

int main(void) {
  struct song s = {.division = 96};
  struct track *lead = song_track(&s, "lead");
  note(lead, 0, 90, 60);
  note(lead, 96, 90, 64);
  text(lead, 50, "verse");
  struct track *bass = song_track(&s, "bass");
  note(bass, 0, 180, 36);
  text(bass, 180, "end");
  song_print(&s);
  struct buffer out = {0};
  for (const struct track *t = s.tracks; t; t = t->next)
    track_write(t, &out);
  printf("%zu bytes\n", out.len);
  struct song copy = {.division = s.division};
  struct reader r = {out.data, out.data + out.len, false};
  while (r.at < r.end && track_read(&copy, &r)) {
  }
  song_print(&copy);
  for (size_t cut = 1; cut < out.len; cut += 7) {
    struct song part = {0};
    struct reader p = {out.data, out.data + cut, false};
    int tracks = 0;
    while (p.at < p.end && track_read(&part, &p))
      tracks++;
    printf("%d", tracks);
    song_free(&part);
  }
  printf("\n");
  song_flatten(&copy);
  song_print(&copy);
  song_free(&copy);
  song_free(&s);
  free(out.data);
  return 0;
}
