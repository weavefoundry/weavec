// A stack of nodes in two locals of one function, one of which makes and pops
// them (RFC 0043 amendment 185, RFC 0061 amendment 46).
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
struct stk { long digit; struct stk *next; };

void print_digits(unsigned long v) {
  struct stk *digits = NULL, *temp;
  while (v != 0) {
    temp = malloc(sizeof *temp);
    if (temp == NULL) abort();
    temp->digit = (long)(v % 10);
    temp->next = digits;
    digits = temp;
    v /= 10;
  }
  while (digits != NULL) {
    temp = digits;
    digits = temp->next;
    printf("%ld", temp->digit);
    free(temp);
  }
}

void print_again(unsigned long v) {
  struct stk *digits = NULL, *temp;
  while (v != 0) {
    temp = malloc(sizeof *temp);
    if (temp == NULL) abort();
    temp->digit = (long)(v % 10);
    temp->next = digits;
    digits = temp;
    v /= 10;
  }
  while (digits != NULL) {
    temp = digits;
    digits = digits->next;
    printf("%ld", temp->digit);
    free(temp);
  }
}
int main(void) { print_digits(1234); print_again(567); return 0; }
