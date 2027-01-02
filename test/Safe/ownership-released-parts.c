// An object of several kinds: a function releases what one of them owns, then
// the object, under the type that they share (RFC 0043, amendment 177). The
// member needs no `= NULL;` if nothing reads it in between.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct object {
  int kind;
  struct object *WEAVEC_OWNED next;
};
struct string {
  struct object object;
  char *WEAVEC_OWNED chars;
  int length;
};
struct pair {
  struct object object;
  char *WEAVEC_OWNED first, *WEAVEC_OWNED second;
};
static size_t allocated;

static void object_free(struct object *WEAVEC_OWNED object) {
  switch (object->kind) {
  case 0: {
    struct string *string = (struct string *)object;
    free(string->chars);
    allocated -= sizeof(struct string) + string->length;
    free(object);
    break;
  }
  default: {
    struct pair *pair = (struct pair *)object;
    free(pair->first);
    free(pair->second);
    free(pair);
    break;
  }
  }
}

static void read_between(struct object *WEAVEC_OWNED object) {
  struct string *string = (struct string *)object;
  free(string->chars); // expected-error {{'string->chars' is moved out and still holds the pointer}}
  printf("%d\n", string->chars[0]);
  free(object);
}

static void read_again(struct object *WEAVEC_OWNED object) {
  struct string *string = (struct string *)object;
  struct string *same = string;
  free(string->chars); // expected-error {{'string->chars' is moved out and still holds the pointer}}
  printf("%d\n", same->chars[0]);
  free(object);
}

static void sometimes(struct object *WEAVEC_OWNED object, int keep) {
  struct string *string = (struct string *)object;
  free(string->chars); // expected-error {{'string->chars' is moved out and still holds the pointer}}
  if (keep)
    return; // expected-error {{'object' may still own its block}}
  free(object);
}

static void show(struct object *object) {
  struct string *string = (struct string *)object;
  if (string->chars != NULL)
    printf("%d\n", string->chars[0]);
}
static void shown(struct object *WEAVEC_OWNED object) {
  struct string *string = (struct string *)object;
  free(string->chars); // expected-error {{'string->chars' is moved out and still holds the pointer}}
  show(object);
  free(object);
}

void all(struct object *a, struct object *b);
void release(struct object *WEAVEC_OWNED object, int how) {
  if (object->next != NULL)
    abort();
  if (how == 0)
    object_free(object);
  else if (how == 1)
    read_between(object);
  else if (how == 2)
    read_again(object);
  else if (how == 3)
    sometimes(object, how);
  else
    shown(object);
}
