// RFC 0061: a bank: accounts in a hash table, a journal of transactions that
// accounts keep pointers to, and commands that a parser reads.
//
// RUN: %convert %s

/* A small bank: accounts by name in a hash table, a journal of transactions,
 * statements and a parser of commands. */
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef long long Cents;
typedef struct Account Account;
typedef struct Posting {
  Account *account;
  Cents amount;
} Posting;
typedef struct Txn {
  int id;
  char *memo;
  Posting *postings;
  size_t npostings;
  bool voided;
  struct Txn *next;
} Txn;
struct Account {
  char *name;
  Cents balance, limit;
  Txn **history;
  size_t nhistory, caphistory;
  Account *chain;
};
typedef struct {
  Account **slots;
  size_t nslots, count;
  Txn *first, *last;
  int next_id;
  char error[80];
} Bank;
static size_t hash(const char *s) {
  size_t h = 5381;
  while (*s)
    h = h * 33 + (unsigned char)*s++;
  return h;
}
static char *dup_range(const char *s, size_t n) {
  char *d = malloc(n + 1);
  if (!d)
    abort();
  memcpy(d, s, n);
  d[n] = 0;
  return d;
}
static Account *find(const Bank *b, const char *name) {
  if (!b->nslots)
    return NULL;
  Account *a = b->slots[hash(name) % b->nslots];
  while (a && strcmp(a->name, name))
    a = a->chain;
  return a;
}
static void grow(Bank *b) {
  size_t n = b->nslots ? b->nslots * 2 : 4;
  Account **slots = calloc(n, sizeof *slots);
  if (!slots)
    abort();
  for (size_t i = 0; i < b->nslots; i++)
    for (Account *a = b->slots[i], *next; a; a = next) {
      next = a->chain;
      size_t h = hash(a->name) % n;
      a->chain = slots[h];
      slots[h] = a;
    }
  free(b->slots);
  b->slots = slots;
  b->nslots = n;
}
static Account *open_account(Bank *b, const char *name, Cents limit) {
  if (find(b, name)) {
    snprintf(b->error, sizeof b->error, "'%s' exists", name);
    return NULL;
  }
  if (b->count >= b->nslots)
    grow(b);
  Account *a = calloc(1, sizeof *a);
  if (!a)
    abort();
  a->name = dup_range(name, strlen(name));
  a->limit = limit;
  Account **slot = &b->slots[hash(name) % b->nslots];
  a->chain = *slot;
  *slot = a;
  b->count++;
  return a;
}
static void remember(Account *a, Txn *t) {
  if (a->nhistory && a->history[a->nhistory - 1] == t)
    return;
  if (a->nhistory == a->caphistory) {
    a->caphistory = a->caphistory ? a->caphistory * 2 : 4;
    Txn **h = realloc(a->history, a->caphistory * sizeof *h);
    if (!h)
      abort();
    a->history = h;
  }
  a->history[a->nhistory++] = t;
}
static void txn_free(Txn *t) {
  if (t) {
    free(t->memo);
    free(t->postings);
    free(t);
  }
}
static Txn *txn_new(const char *memo) {
  Txn *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  t->memo = dup_range(memo, strlen(memo));
  return t;
}
static void txn_add(Txn *t, Account *a, Cents amount) {
  Posting *p = realloc(t->postings, (t->npostings + 1) * sizeof *p);
  if (!p)
    abort();
  t->postings = p;
  t->postings[t->npostings].account = a;
  t->postings[t->npostings++].amount = amount;
}
static bool txn_post(Bank *b, Txn *t) {
  Cents sum = 0;
  for (size_t i = 0; i < t->npostings; i++)
    sum += t->postings[i].amount;
  if (sum != 0) {
    snprintf(b->error, sizeof b->error, "'%s' does not balance", t->memo);
    txn_free(t);
    return false;
  }
  for (size_t i = 0; i < t->npostings; i++) {
    const Posting *p = &t->postings[i];
    if (p->account->balance + p->amount < -p->account->limit) {
      snprintf(b->error, sizeof b->error, "'%s' has too little",
               p->account->name);
      txn_free(t);
      return false;
    }
  }
  t->id = ++b->next_id;
  for (size_t i = 0; i < t->npostings; i++) {
    t->postings[i].account->balance += t->postings[i].amount;
    remember(t->postings[i].account, t);
  }
  if (b->last)
    b->last->next = t;
  else
    b->first = t;
  b->last = t;
  return true;
}
static Txn *txn_find(Bank *b, int id) {
  for (Txn *t = b->first; t; t = t->next)
    if (t->id == id)
      return t;
  return NULL;
}
static bool txn_void(Bank *b, int id) {
  Txn *t = txn_find(b, id);
  if (!t || t->voided) {
    snprintf(b->error, sizeof b->error, "no transaction %d", id);
    return false;
  }
  Txn *back = txn_new("void");
  for (size_t i = 0; i < t->npostings; i++)
    txn_add(back, t->postings[i].account, -t->postings[i].amount);
  if (!txn_post(b, back))
    return false;
  t->voided = true;
  return true;
}
static void statement(const Account *a) {
  printf("%s %lld.%02lld\n", a->name, a->balance / 100,
         a->balance < 0 ? -a->balance % 100 : a->balance % 100);
  for (size_t i = 0; i < a->nhistory; i++) {
    const Txn *t = a->history[i];
    Cents sum = 0;
    for (size_t k = 0; k < t->npostings; k++)
      if (t->postings[k].account == a)
        sum += t->postings[k].amount;
    printf("  #%d %-12s %lld%s\n", t->id, t->memo, sum,
           t->voided ? " (void)" : "");
  }
}
static char *word(char **at) {
  char *p = *at;
  while (isspace((unsigned char)*p))
    p++;
  if (!*p)
    return NULL;
  char *w = p;
  while (*p && !isspace((unsigned char)*p))
    p++;
  if (*p)
    *p++ = 0;
  *at = p;
  return w;
}
static bool command(Bank *b, const char *line) {
  char *text = dup_range(line, strlen(line)), *at = text;
  bool ok = false;
  char *verb = word(&at);
  if (!verb) {
    ok = true;
    goto done;
  }
  if (!strcmp(verb, "open")) {
    char *name = word(&at), *limit = word(&at);
    ok = name && open_account(b, name, limit ? atoll(limit) : 0);
  } else if (!strcmp(verb, "move")) {
    char *from = word(&at), *to = word(&at), *amount = word(&at),
         *memo = word(&at);
    Account *a = from ? find(b, from) : NULL, *z = to ? find(b, to) : NULL;
    if (!a || !z || !amount) {
      snprintf(b->error, sizeof b->error, "move: who?");
      goto done;
    }
    Txn *t = txn_new(memo ? memo : "-");
    txn_add(t, a, -atoll(amount));
    txn_add(t, z, atoll(amount));
    ok = txn_post(b, t);
  } else if (!strcmp(verb, "void")) {
    char *id = word(&at);
    ok = id && txn_void(b, atoi(id));
  } else if (!strcmp(verb, "show")) {
    char *name = word(&at);
    Account *a = name ? find(b, name) : NULL;
    if (a) {
      statement(a);
      ok = true;
    } else
      snprintf(b->error, sizeof b->error, "show: who?");
  } else
    snprintf(b->error, sizeof b->error, "what is '%s'?", verb);
done:
  free(text);
  return ok;
}
static bool close_account(Bank *b, const char *name) {
  for (Account **p = b->nslots ? &b->slots[hash(name) % b->nslots] : NULL;
       p && *p; p = &(*p)->chain)
    if (!strcmp((*p)->name, name)) {
      Account *a = *p;
      if (a->nhistory)
        return false;
      *p = a->chain;
      free(a->name);
      free(a->history);
      free(a);
      b->count--;
      return true;
    }
  return false;
}
static void bank_free(Bank *b) {
  for (Txn *t = b->first; t;) {
    Txn *next = t->next;
    txn_free(t);
    t = next;
  }
  for (size_t i = 0; i < b->nslots; i++)
    for (Account *a = b->slots[i]; a;) {
      Account *next = a->chain;
      free(a->name);
      free(a->history);
      free(a);
      a = next;
    }
  free(b->slots);
  memset(b, 0, sizeof *b);
}
int main(void) {
  Bank bank = {0};
  static const char *const script[] = {"open cash 100000",
                                       "open ann",
                                       "open bob 500",
                                       "open rent",
                                       "open ann",
                                       "move cash ann 5000 pay",
                                       "move ann rent 3000 may",
                                       "move ann rent 3000 june",
                                       "move bob rent 400 share",
                                       "move bob bob 7",
                                       "void 2",
                                       "void 2",
                                       "",
                                       "dance",
                                       "move ann",
                                       "show ann",
                                       "show bob",
                                       "show rent",
                                       "open tmp",
                                       "show nobody"};
  for (size_t i = 0; i < sizeof script / sizeof *script; i++)
    if (!command(&bank, script[i]))
      printf("%s: %s\n", script[i], bank.error);
  printf("%d %d %zu\n", close_account(&bank, "tmp"),
         close_account(&bank, "ann"), bank.count);
  bank_free(&bank);
}
