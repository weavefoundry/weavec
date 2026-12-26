// Streams, directories and what else the library makes and releases with a
// function of its own are owned as blocks are (RFC 0043, amendment 165).
// `stdin` and its kin are always there: an owner holds one and need not
// release it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

int chosen(const char *path) {
  FILE *in = path ? fopen(path, "r") : stdin;
  if (in == NULL)
    return -1;
  int c = getc(in);
  if (in != stdin)
    fclose(in);
  return c;
}

int replaced(const char *path) {
  FILE *in = stdin;
  if (strcmp(path, "-") != 0) {
    in = fopen(path, "r");
    if (!in)
      return -1;
  }
  int c = getc(in);
  if (in == stdin)
    return c;
  fclose(in);
  return c;
}

int standard(int quiet) {
  FILE *out = quiet ? stderr : stdout;
  return fputs("done\n", out);
}

int left(const char *path) {
  FILE *in = fopen(path, "r");
  if (!in)
    return -1;
  int c = getc(in);
  if (c == EOF)
    return 0; // expected-error {{returning while 'in' may still own its block [weavec-safe:owner-leak]}}
  fclose(in);
  return c;
}

int after(const char *path) {
  FILE *in = fopen(path, "r");
  if (!in)
    return -1;
  fclose(in);
  return getc(in); // expected-error {{'in' is used after it was released by 'fclose' [weavec-safe:owner-moved]}}
}

int twice(const char *path) {
  FILE *in = fopen(path, "r");
  if (!in)
    return -1;
  if (ferror(in))
    fclose(in);
  return fclose(in); // expected-error {{'in' is used after it may have been released by 'fclose' [weavec-safe:owner-moved]}}
}

int command(const char *path) {
  FILE *in = popen(path, "r");
  if (!in)
    return -1;
  return fclose(in); // expected-error {{'in' is from 'popen', and 'fclose' does not release it [weavec-safe:owner-source]}}
}

void freed(const char *path) {
  FILE *in = fopen(path, "r");
  free(in); // expected-error {{'in' is from 'fopen', and 'free' does not release it [weavec-safe:owner-source]}}
}

int either(const char *path, int run) {
  FILE *in = run ? popen(path, "r") : fopen(path, "r");
  if (!in)
    return -1;
  int c = getc(in);
  return run ? pclose(in) : fclose(in) + c;
}

int entries(const char *path) {
  DIR *d = opendir(path);
  if (!d)
    return -1;
  int n = 0;
  struct dirent *e;
  while ((e = readdir(d)) != NULL)
    n += e->d_name[0] != '.';
  closedir(d);
  return n;
}

int again(const char *path) {
  if (freopen(path, "w", stdout) == NULL)
    return -1;
  FILE *f = fopen(path, "r");
  if (!f)
    return -1;
  f = freopen(path, "a", f);
  if (!f)
    return -1;
  fclose(f);
  return 0;
}

struct log {
  FILE *WEAVEC_OWNED out;
  int level;
};

struct log *WEAVEC_OWNED log_new(const char *path) {
  struct log *l = calloc(1, sizeof *l);
  if (!l)
    return NULL;
  l->out = strcmp(path, "-") == 0 ? stdout : fopen(path, "a");
  if (!l->out) {
    free(l);
    return NULL;
  }
  return l;
}

void log_free(struct log *WEAVEC_OWNED l) {
  if (l->out != NULL && l->out != stdout && l->out != stderr)
    fclose(l->out);
  free(l);
}

void log_lost(struct log *WEAVEC_OWNED l) {
  if (l->level > 0 && l->out)
    fclose(l->out);
  free(l); // expected-error {{'l->out' may still own its block when 'l' is released [weavec-safe:owner-leak]}}
}

void log_end(struct log *l) {
  if (l->out && l->out != stdout)
    fclose(l->out);
  l->out = stdout;
}

FILE *WEAVEC_OWNED open_in(const char *path) {
  if (path == NULL)
    return stdin;
  return fopen(path, "r");
}

int first(const char *path) {
  FILE *f = open_in(path);
  if (!f)
    return -1;
  int c = getc(f);
  if (f != stdin)
    fclose(f);
  return c;
}

struct plain {
  FILE *out;
};

int plain_open(struct plain *p, const char *path) {
  p->out = fopen(path, "a"); // expected-error {{'fopen' returns an owner and 'p->out' is not one: the block would have no owner [weavec-safe:owner-leak]}}
  return p->out ? 0 : -1;
}

void finish(FILE *f) {
  fclose(f); // expected-error {{'f' is released by 'fclose' and is not an owner [weavec-safe:owner-source]}}
}
