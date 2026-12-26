// A gap buffer with an editor on it that can undo.
// RUN: %convert %s
// RUN: %convert --fortified %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A gap buffer with an undo stack. */
typedef struct {
  char *buf;
  size_t cap;
  size_t gap_start, gap_end;
} GapBuffer;

typedef enum { EDIT_INSERT, EDIT_DELETE } EditKind;

typedef struct Edit {
  EditKind kind;
  size_t pos;
  char *text;
  struct Edit *prev;
} Edit;

typedef struct {
  GapBuffer gb;
  Edit *undo;
  int undo_depth;
} Editor;

static size_t gb_len(const GapBuffer *g) {
  return g->cap - (g->gap_end - g->gap_start);
}

static int gb_init(GapBuffer *g, size_t cap) {
  g->buf = malloc(cap);
  if (!g->buf) return -1;
  g->cap = cap;
  g->gap_start = 0;
  g->gap_end = cap;
  return 0;
}

static void gb_move(GapBuffer *g, size_t pos) {
  if (pos < g->gap_start) {
    size_t n = g->gap_start - pos;
    memmove(g->buf + g->gap_end - n, g->buf + pos, n);
    g->gap_start -= n;
    g->gap_end -= n;
  } else if (pos > g->gap_start) {
    size_t n = pos - g->gap_start;
    memmove(g->buf + g->gap_start, g->buf + g->gap_end, n);
    g->gap_start += n;
    g->gap_end += n;
  }
}

static int gb_reserve(GapBuffer *g, size_t need) {
  if (g->gap_end - g->gap_start >= need) return 0;
  size_t len = gb_len(g);
  size_t cap = g->cap * 2;
  while (cap - len < need) cap *= 2;
  char *nb = malloc(cap);
  if (!nb) return -1;
  size_t tail = g->cap - g->gap_end;
  memcpy(nb, g->buf, g->gap_start);
  memcpy(nb + cap - tail, g->buf + g->gap_end, tail);
  free(g->buf);
  g->buf = nb;
  g->gap_end = cap - tail;
  g->cap = cap;
  return 0;
}

static int gb_insert(GapBuffer *g, size_t pos, const char *s, size_t n) {
  if (gb_reserve(g, n) != 0) return -1;
  gb_move(g, pos);
  memcpy(g->buf + g->gap_start, s, n);
  g->gap_start += n;
  return 0;
}

static char *gb_slice(const GapBuffer *g, size_t pos, size_t n) {
  char *out = malloc(n + 1);
  if (!out) return NULL;
  for (size_t i = 0; i < n; i++) {
    size_t at = pos + i;
    if (at >= g->gap_start) at += g->gap_end - g->gap_start;
    out[i] = g->buf[at];
  }
  out[n] = '\0';
  return out;
}

static void push_edit(Editor *ed, EditKind kind, size_t pos, char *text) {
  Edit *e = malloc(sizeof(Edit));
  if (!e) {
    free(text);
    return;
  }
  e->kind = kind;
  e->pos = pos;
  e->text = text;
  e->prev = ed->undo;
  ed->undo = e;
  ed->undo_depth++;
}

static void ed_insert(Editor *ed, size_t pos, const char *s) {
  if (gb_insert(&ed->gb, pos, s, strlen(s)) == 0)
    push_edit(ed, EDIT_INSERT, pos, strdup(s));
}

static void ed_delete(Editor *ed, size_t pos, size_t n) {
  char *old = gb_slice(&ed->gb, pos, n);
  gb_move(&ed->gb, pos);
  ed->gb.gap_end += n;
  push_edit(ed, EDIT_DELETE, pos, old);
}

static int ed_undo(Editor *ed) {
  Edit *e = ed->undo;
  if (!e) return 0;
  ed->undo = e->prev;
  ed->undo_depth--;
  if (e->text) {
    if (e->kind == EDIT_INSERT) {
      gb_move(&ed->gb, e->pos);
      ed->gb.gap_end += strlen(e->text);
    } else {
      gb_insert(&ed->gb, e->pos, e->text, strlen(e->text));
    }
  }
  free(e->text);
  free(e);
  return 1;
}

static void ed_free(Editor *ed) {
  while (ed->undo) {
    Edit *prev = ed->undo->prev;
    free(ed->undo->text);
    free(ed->undo);
    ed->undo = prev;
  }
  free(ed->gb.buf);
}

static void show(const Editor *ed) {
  char *s = gb_slice(&ed->gb, 0, gb_len(&ed->gb));
  printf("[%s] undo=%d\n", s ? s : "", ed->undo_depth);
  free(s);
}

int main(void) {
  Editor ed = {0};
  if (gb_init(&ed.gb, 8) != 0) return 1;
  ed_insert(&ed, 0, "hello world");
  show(&ed);
  ed_insert(&ed, 5, ", dear");
  show(&ed);
  ed_delete(&ed, 0, 7);
  show(&ed);
  while (ed_undo(&ed)) show(&ed);
  ed_free(&ed);
  return 0;
}
