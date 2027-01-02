// Lists built and freed by the function that uses them, with no function that
// makes or frees a node: at the head, at the tail, in order, and one turned
// around (RFC 0061 amendment 43).
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>

struct node {
  struct node *next;
  int value;
};

struct item {
  int key;
  struct item *next;
};

static int at_the_head(int n) {
  struct node *head = NULL;
  for (int i = 0; i < n; i++) {
    struct node *made = malloc(sizeof *made);
    if (made == NULL)
      abort();
    made->value = i;
    made->next = head;
    head = made;
  }
  int sum = 0;
  for (const struct node *at = head; at != NULL; at = at->next)
    sum += at->value;
  while (head != NULL) {
    struct node *next = head->next;
    free(head);
    head = next;
  }
  return sum;
}

static int at_the_tail(int n) {
  struct item *head = NULL, *tail = NULL;
  for (int i = 0; i < n; i++) {
    struct item *made = malloc(sizeof *made);
    if (made == NULL)
      abort();
    made->key = i;
    made->next = NULL;
    if (tail != NULL)
      tail->next = made;
    else
      head = made;
    tail = made;
  }
  int last = tail != NULL ? tail->key : -1;
  while (head != NULL) {
    struct item *next = head->next;
    free(head);
    head = next;
  }
  return last;
}

static int turned_around(int n) {
  struct node *head = NULL;
  for (int i = 0; i < n; i++) {
    struct node *made = malloc(sizeof *made);
    if (made == NULL)
      abort();
    made->value = i;
    made->next = head;
    head = made;
  }
  struct node *back = NULL;
  while (head != NULL) {
    struct node *next = head->next;
    head->next = back;
    back = head;
    head = next;
  }
  int first = back != NULL ? back->value : -1;
  while (back != NULL) {
    struct node *next = back->next;
    free(back);
    back = next;
  }
  return first;
}

int main(void) {
  printf("%d %d %d\n", at_the_head(10), at_the_tail(10), turned_around(10));
  return 0;
}
