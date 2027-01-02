// A loop that takes every node that matches out of a singly linked list, with
// a pointer to the node before (RFC 0043, amendment 174), as it is written in
// C, and with each of its usual mistakes.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct object {
  int marked;
  struct object *WEAVEC_OWNED next;
};
struct vm {
  struct object *WEAVEC_OWNED objects;
  struct object *WEAVEC_OWNED dead;
};
static struct vm vm;

// The node after is kept first.
static void next_first(struct vm *vm) {
  struct object *previous = NULL, *object = vm->objects;
  while (object != NULL) {
    struct object *next = object->next;
    if (object->marked) {
      previous = object;
    } else {
      if (previous != NULL)
        previous->next = next;
      else
        vm->objects = next;
      free(object);
    }
    object = next;
  }
}

// The walk goes on first.
static void step_first(void) {
  struct object *previous = NULL;
  struct object *object = vm.objects;
  while (object != NULL) {
    if (object->marked) {
      object->marked = 0;
      previous = object;
      object = object->next;
    } else {
      struct object *unreached = object;
      object = object->next;
      if (previous != NULL) {
        previous->next = object;
      } else {
        vm.objects = object;
      }
      free(unreached);
    }
  }
}

// The node is taken out first, and its link read twice.
static void link_twice(struct vm *vm) {
  struct object *previous = NULL, *object = vm->objects;
  while (object) {
    if (object->marked) {
      previous = object;
      object = object->next;
      continue;
    }
    struct object *unreached = object;
    if (previous)
      previous->next = object->next;
    else
      vm->objects = object->next;
    object = object->next;
    free(unreached);
  }
}

// The same, and the node is named once it is out.
static void named_last(struct vm *vm) {
  struct object *previous = NULL, *object = vm->objects, *unreached;
  while (object) {
    if (object->marked) {
      previous = object;
      object = object->next;
    } else {
      if (previous)
        previous->next = object->next;
      else
        vm->objects = object->next;
      unreached = object;
      object = object->next;
      free(unreached);
    }
  }
}

// Into another list.
static void to_another(struct vm *vm) {
  struct object *previous = NULL, *object = vm->objects;
  while (object) {
    if (object->marked) {
      previous = object;
      object = object->next;
    } else {
      struct object *unreached = object;
      object = object->next;
      if (previous)
        previous->next = object;
      else
        vm->objects = object;
      unreached->next = vm->dead;
      vm->dead = unreached;
    }
  }
}

// `previous` is not always the node before.
static void behind(struct vm *vm) {
  struct object *previous = NULL, *object = vm->objects;
  while (object) {
    if (object->marked) { // expected-error {{'object' points into what}}
      if (object->marked == 2)
        previous = object;
      object = object->next;
    } else {
      struct object *unreached = object;
      object = object->next;
      if (previous)
        previous->next = object; // expected-error {{owner-source}}
      else
        vm->objects = object; // expected-error {{owner-source}}
      free(unreached); // expected-error {{owner-moved}}
    }
  }
}

// `previous` is the node that was released.
static void freed_previous(struct vm *vm) {
  struct object *previous = NULL, *object = vm->objects;
  while (object) {
    if (object->marked) { // expected-error {{'object' points into what}}
      previous = object;
      object = object->next;
    } else {
      struct object *unreached = object;
      object = object->next;
      if (previous)
        previous->next = object; // expected-error {{'previous' points into what 'unreached' owned}} expected-error {{owner-source}}
      else
        vm->objects = object; // expected-error {{owner-source}}
      previous = unreached; // expected-error {{'unreached' owns its block on some paths}}
      free(unreached);
    }
  }
}

// Nothing releases the node.
static void leaked(struct vm *vm) {
  struct object *previous = NULL, *object = vm->objects;
  while (object) {
    if (object->marked) {
      previous = object;
      object = object->next;
    } else {
      struct object *unreached = object;
      object = object->next;
      if (previous)
        previous->next = object;
      else
        vm->objects = object;
      if (unreached->marked == 7)
        free(unreached);
    } // expected-error {{'unreached' goes out of scope while it may still own its block}}
  }
}

// The walk reads the node that was released.
static void read_after(struct vm *vm) {
  struct object *previous = NULL, *object = vm->objects;
  while (object) {
    if (object->marked) {
      previous = object;
      object = object->next;
    } else {
      struct object *unreached = object;
      if (previous)
        previous->next = object->next;
      else
        vm->objects = object->next;
      free(unreached);
      object = object->next; // expected-error {{'object' points into what 'unreached' owned before it was released}}
    }
  }
}

// It is released twice.
static void twice(struct vm *vm) {
  struct object *previous = NULL, *object = vm->objects;
  while (object) {
    if (object->marked) {
      previous = object;
      object = object->next;
    } else {
      struct object *unreached = object;
      object = object->next;
      if (previous)
        previous->next = object;
      else
        vm->objects = object;
      free(unreached);
      free(unreached); // expected-error {{'unreached' is used after it was released}}
    }
  }
}

void all(struct vm *vm) {
  next_first(vm);
  step_first();
  link_twice(vm);
  named_last(vm);
  to_another(vm);
  behind(vm);
  freed_previous(vm);
  leaked(vm);
  read_after(vm);
  twice(vm);
}
