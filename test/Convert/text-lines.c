// An editor over lines of text: insert, split and delete.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct line {
  char *text;
  size_t length;
};

struct editor {
  struct line *lines;
  size_t n_lines;
  size_t cap_lines;
};

static int insert_line(struct editor *ed, size_t at, const char *text) {
  if (at > ed->n_lines)
    return -1;
  if (ed->n_lines == ed->cap_lines) {
    size_t cap = ed->cap_lines ? ed->cap_lines * 2 : 4;
    struct line *lines = realloc(ed->lines, cap * sizeof *lines);
    if (!lines)
      return -1;
    ed->lines = lines;
    ed->cap_lines = cap;
  }
  char *copy = strdup(text);
  if (!copy)
    return -1;
  memmove(&ed->lines[at + 1], &ed->lines[at],
          (ed->n_lines - at) * sizeof *ed->lines);
  ed->lines[at].text = copy;
  ed->lines[at].length = strlen(copy);
  ed->n_lines++;
  return 0;
}

static void delete_line(struct editor *ed, size_t at) {
  if (at >= ed->n_lines)
    return;
  free(ed->lines[at].text);
  memmove(&ed->lines[at], &ed->lines[at + 1],
          (ed->n_lines - at - 1) * sizeof *ed->lines);
  ed->n_lines--;
}

static int insert_text(struct editor *ed, size_t at, size_t column,
                       const char *text) {
  if (at >= ed->n_lines)
    return -1;
  struct line *line = &ed->lines[at];
  if (column > line->length)
    column = line->length;
  size_t n = strlen(text);
  char *grown = realloc(line->text, line->length + n + 1);
  if (!grown)
    return -1;
  memmove(grown + column + n, grown + column, line->length - column + 1);
  memcpy(grown + column, text, n);
  line->text = grown;
  line->length += n;
  return 0;
}

/* Splits a line in two at `column`. */
static int split_line(struct editor *ed, size_t at, size_t column) {
  if (at >= ed->n_lines)
    return -1;
  struct line *line = &ed->lines[at];
  if (column > line->length)
    column = line->length;
  if (insert_line(ed, at + 1, line->text + column) != 0)
    return -1;
  line = &ed->lines[at];
  line->text[column] = '\0';
  line->length = column;
  return 0;
}

static void editor_free(struct editor *ed) {
  for (size_t i = 0; i < ed->n_lines; i++)
    free(ed->lines[i].text);
  free(ed->lines);
  ed->lines = NULL;
  ed->n_lines = ed->cap_lines = 0;
}

int main(void) {
  struct editor ed = {0};
  const char *text[] = {"one", "two three", "four", "five", "six"};
  for (size_t i = 0; i < 5; i++)
    if (insert_line(&ed, i, text[i]) != 0)
      return 1;
  delete_line(&ed, 3);
  split_line(&ed, 1, 4);
  insert_text(&ed, 1, 3, " and a half");
  insert_line(&ed, 0, "zero");
  for (size_t i = 0; i < ed.n_lines; i++)
    printf("%zu %s (%zu)\n", i, ed.lines[i].text, ed.lines[i].length);
  editor_free(&ed);
  return 0;
}
