// RFC 0043 amendment 198: a stream of memory is an owner that fclose()
// releases, the text that open_memstream() makes is another, and a stream that
// fmemopen() makes refers to its buffer (RFC 0070).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <weavec.h>
char *WEAVEC_OWNED join(const char *a, const char *b) {
  char *text = NULL;
  size_t size = 0;
  FILE *f = open_memstream(&text, &size);
  if (!f)
    return NULL;
  fprintf(f, "%s-%s", a, b);
  if (fclose(f) != 0) {
    free(text);
    return NULL;
  }
  return text;
}
wchar_t *WEAVEC_OWNED wide(const wchar_t *a) {
  wchar_t *text = NULL;
  size_t size = 0;
  FILE *f = open_wmemstream(&text, &size);
  if (!f)
    return NULL;
  fputws(a, f);
  fclose(f);
  return text;
}
int parsed(char *buffer, size_t size) {
  FILE *f = fmemopen(buffer, size, "r");
  int n = 0;
  if (f) {
    if (fscanf(f, "%d", &n) != 1)
      n = -1;
    fclose(f);
  }
  return n;
}
// The text is the program's, and so is the stream.
void text_lost(void) {
  char *text = NULL;
  size_t size = 0;
  FILE *f = open_memstream(&text, &size);
  if (!f)
    return;
  fputs("abc", f);
  fclose(f);
// expected-error@+1 {{'text' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
void stream_lost(void) {
  char *text = NULL;
  size_t size = 0;
  FILE *f = open_memstream(&text, &size);
  if (!f)
    return;
  free(text);
// expected-error@+1 {{'f' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
void other_family(void) {
  char *text = NULL;
  size_t size = 0;
  FILE *f = open_memstream(&text, &size);
  if (!f)
    return;
// expected-error@+1 {{'f' is from 'open_memstream', and 'free' does not release it [weavec-safe:owner-source]}}
  free(f);
  free(text);
}
// The stream uses the buffer as long as it is open.
void buffer_first(void) {
  char *buffer = strdup("12");
  if (!buffer)
    return;
  FILE *f = fmemopen(buffer, 2, "r");
  free(buffer);
  if (f) {
// expected-error@+1 {{'f' points into what 'buffer' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
    fgetc(f);
    fclose(f);
  }
}
FILE *WEAVEC_OWNED local_buffer(void) {
  char buffer[4] = "12";
// expected-error@+1 {{the address of local 'buffer' cannot be returned: it is gone when 'local_buffer' returns [weavec-safe:escape]}}
  return fmemopen(buffer, 2, "r");
}
