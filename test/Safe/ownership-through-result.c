// RFC 0043 amendment 127: a member assigned through what a call returns
// (`record(e)->text = t;`) is one of a local that is given the result.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct edit {
  char *WEAVEC_OWNED text;
  struct edit *WEAVEC_OWNED next;
  struct {
    char *WEAVEC_OWNED name;
  } by;
};
struct editor {
  struct edit *WEAVEC_OWNED undo;
};

static struct edit *record(struct editor *e) {
  struct edit *made = calloc(1, sizeof *made);
  if (!made)
    abort();
  made->next = e->undo;
  e->undo = made;
  return made;
}
struct edit *last(struct editor *e WEAVEC_LIFETIMEBOUND);
struct edit *current(void);
char *WEAVEC_OWNED next_word(struct editor *e);

void inserted(struct editor *e) { record(e)->text = strdup("a"); }
void named(struct editor *e) { record(e)->by.name = strdup("a"); }
void moved(struct editor *e) {
  char *text = strdup("a");
  record(e)->text = text;
}
void declared(struct editor *e) { last(e)->text = strdup("a"); }
void global(void) { current()->text = strdup("a"); }
void nested(struct editor *e) { record(e)->text = next_word(e); }

void again(struct editor *e) {
  char *text = strdup("a");
  record(e)->text = text;
  free(text); // expected-error {{'text' is given up again after it was moved into 'record(e)->text' [weavec-safe:owner-moved]}}
}
void borrowed(struct editor *e, char *text) {
  record(e)->text = text; // expected-error {{'record(e)->text' is an owner and 'text' is borrowed for this call [weavec-safe:owner-source]}} expected-error {{'text' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
}
