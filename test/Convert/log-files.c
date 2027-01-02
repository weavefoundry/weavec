// A log that writes to a file or to the standard output, and functions that
// open, copy and close files (RFC 0043, amendment 165).
// RUN: %convert %s
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct logger {
  FILE *out;
  char *name;
  int lines;
};

struct logger *logger_new(const char *path, const char *name) {
  struct logger *l = calloc(1, sizeof *l);
  if (!l)
    return NULL;
  if (strcmp(path, "-") == 0) {
    l->out = stdout;
  } else {
    l->out = fopen(path, "a");
    if (!l->out) {
      free(l);
      return NULL;
    }
  }
  l->name = strdup(name);
  return l;
}

void logger_free(struct logger *l) {
  if (!l)
    return;
  if (l->out != stdout)
    fclose(l->out);
  free(l->name);
  free(l);
}

void logger_put(struct logger *l, const char *text) {
  fprintf(l->out, "%s: %d %s\n", l->name ? l->name : "?", ++l->lines, text);
}

static int copy(FILE *in, FILE *out) {
  char buffer[256];
  size_t n;
  while ((n = fread(buffer, 1, sizeof buffer, in)) > 0)
    if (fwrite(buffer, 1, n, out) != n)
      return -1;
  return ferror(in) ? -1 : 0;
}

static int cat(const char *path) {
  FILE *in = strcmp(path, "-") ? fopen(path, "r") : stdin;
  if (!in) {
    fprintf(stderr, "cannot open %s\n", path);
    return 1;
  }
  int status = copy(in, stdout) != 0;
  if (in != stdin)
    fclose(in);
  return status;
}

static void finish(FILE *f) {
  if (f && f != stdout)
    fclose(f);
}

static int has(const char *path, const char *name) {
  DIR *d = opendir(path);
  if (!d)
    return -1;
  int found = 0;
  struct dirent *e;
  while ((e = readdir(d)) != NULL)
    if (strcmp(e->d_name, name) == 0) {
      found = 1;
      break;
    }
  closedir(d);
  return found;
}

int main(int argc, char **argv) {
  struct logger *l = logger_new("-", "log-files");
  if (!l)
    return 1;
  int status = 0;
  for (int i = 1; i < argc; i++)
    status |= cat(argv[i]);
  logger_put(l, "copied");
  FILE *f = tmpfile();
  if (f) {
    fputs("text\n", f);
    rewind(f);
    status |= copy(f, stdout) != 0;
  }
  finish(f);
  finish(argc > 9 ? NULL : stdout);
  logger_put(l, has("/", "no such file") == 0 ? "none" : "one");
  logger_free(l);
  return status;
}
