// RFC 0069 amendment 6: what a function returns, or keeps, of a struct that it
// is given may be only what the struct holds, and no pointer into the struct:
// its body shows it, or the types do. `p->now = lex(&p->lexer)` then keeps in
// the parser what its lexer reads.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stddef.h>
#include <string.h>
#include <weavec.h>
struct text { const char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(length) at; size_t length; };
struct token { int kind; struct text text; };
struct lexer { const char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(size) source; size_t size, pos; char buffer[8]; };
struct parser { struct lexer lexer; struct token now; };
static struct token lex(struct lexer *l) {
  struct token t = {0};
  t.text = (struct text){.at = &l->source[l->pos], .length = l->size - l->pos};
  return t;
}
static struct token lex_inner(struct lexer *l) {
  struct token t = {0};
  t.text = (struct text){.at = l->buffer, .length = 8};
  return t;
}
static struct token lex2(struct lexer *l) { return lex(l); }
void a1(struct parser *p) { p->now = lex(&p->lexer); }
void a2(struct parser *p) { struct token t = lex(&p->lexer); p->now = t; }
void a3(struct parser *p) { p->now.text.at = p->lexer.source; p->now.text.length = 0; }
// expected-error@+1 {{'p' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void a4(struct parser *p) { p->now = lex_inner(&p->lexer); }
// expected-error@+1 {{'q' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void a5(struct parser *p, struct parser *q) { p->now = lex(&q->lexer); }
void a6(struct parser *p) { p->now = lex2(&p->lexer); }
void a7(void) { struct parser p = {.lexer = {.source = "abc", .size = 3}}; p.now = lex(&p.lexer); p.now = lex2(&p.lexer); a1(&p); }
struct token a8(void) { struct lexer l = {.source = "abc", .size = 3}; return lex(&l); }
// expected-error@+1 {{the address of local 'l' cannot be returned: it is gone when 'a9' returns [weavec-safe:escape]}}
struct token a9(void) { struct lexer l = {.source = "abc", .size = 3}; return lex_inner(&l); }
struct tokenizer { const char *WEAVEC_BORROWED WEAVEC_NULL_TERMINATED at; };
static const char *word(struct tokenizer *t) { const char *s = t->at; return s; }
// expected-error@+1 {{'t' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b1(struct tokenizer *t, struct tokenizer *u) { u->at = word(t); }
void b2(struct tokenizer *t) { t->at = word(t); }

struct piece { const char *WEAVEC_BORROWED WEAVEC_COUNTED_BY(length) at; size_t length; };
struct source { char kept[8]; struct piece in; };
struct query { struct piece name; };
static void read_kept(struct source *r, struct query *out) { out->name = (struct piece){.at = r->kept, .length = 8}; }
static void read_in(struct source *r, struct query *out) { out->name = r->in; }
// expected-error@+2 {{conflicting types for 'b1'}}
// expected-error@+1 {{'r' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be passed to 'read_kept', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
void b1(struct query *out) { struct source r = {0}; read_kept(&r, out); }
// expected-error@+2 {{conflicting types for 'b2'}}
// expected-error@+1 {{'r' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be passed to 'read_kept', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
void b2(struct query *out, const char *WEAVEC_COUNTED_BY(8) WEAVEC_KEPT_BY(out) s) { struct source r = {.in = {.at = s, .length = 8}}; read_kept(&r, out); }
struct nums { const int *WEAVEC_BORROWED at; };
struct box { int n; int many[4]; struct nums v; };
static struct nums first(struct box *b) { return (struct nums){b->many}; }
// expected-error@+1 {{the address of local 'b' cannot be returned: it is gone when 'b3' returns [weavec-safe:escape]}}
struct nums b3(void) { struct box b = {0}; return first(&b); }
struct words { int words[4]; struct piece in; };
static void as_bytes(struct words *r, struct query *out) { out->name = (struct piece){.at = (const char *)r->words, .length = sizeof r->words}; }
// expected-error@+1 {{'r' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be passed to 'as_bytes', which keeps it in a struct that is not this function's [weavec-safe:escape]}}
void b4(struct query *out) { struct words r = {0}; as_bytes(&r, out); }
static struct piece bytes_of(struct words *r) { return (struct piece){.at = (const char *)r->words, .length = sizeof r->words}; }
// expected-error@+1 {{the address of local 'r' cannot be returned: it is gone when 'b5' returns [weavec-safe:escape]}}
struct piece b5(void) { struct words r = {0}; return bytes_of(&r); }
struct holder { struct words w; struct piece s; };
// expected-error@+1 {{'h' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void b6(struct holder *h) { h->s = bytes_of(&h->w); }
struct buffer { char *WEAVEC_OWNED WEAVEC_COUNTED_BY(length) at; size_t length; };
void text_fill(struct buffer *t);
void text_drop(struct buffer *WEAVEC_DROPS t);
static struct piece text_all(struct buffer *t) { return (struct piece){.at = t->at, .length = t->length}; }
// expected-error@+1 {{'s' was taken from 't' before the call to 'text_drop', which may release or replace what 't' owns [weavec-safe:stale-borrow]}}
struct piece b7(void) { struct buffer t = {0}; text_fill(&t); struct piece s = text_all(&t); text_drop(&t); return s; }
// expected-error@+1 {{'s' points into what 't.at' owned before it was moved into 'g' [weavec-safe:stale-borrow]}}
struct piece b8(void) { static struct buffer g; struct buffer t = {0}; text_fill(&t); struct piece s = text_all(&t); text_drop(&g); g = t; return s; }
struct doc { struct buffer t; struct piece all; };
void b9(struct doc *d) { d->all = text_all(&d->t); }
static const char *deep(struct source *r) { char *at = r->kept; return at; }
// expected-error@+1 {{the address of local 'r' cannot be returned: it is gone when 'c1' returns [weavec-safe:escape]}}
const char *c1(void) { struct source r = {0}; return deep(&r); }
static const char *step(struct source *r) { r++; return r->in.at; }
// expected-error@+1 {{'r' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
static void self(struct source *r) { r->in.at = r->kept; r->in.length = 8; }
static struct piece in_of(struct source *r) { return r->in; }
// expected-error@+1 {{'r' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be returned [weavec-safe:escape]}}
struct piece c2(void) { struct source r = {0}; r.in.at = r.kept; r.in.length = 8; return in_of(&r); }
// expected-error@+1 {{the address of local 'r' cannot be returned: it is gone when 'c3' returns [weavec-safe:escape]}}
struct piece c3(void) { char text[8] = "abc"; struct source r = {.in = {.at = text, .length = 8}}; return in_of(&r); }
struct piece c4(void) { struct source r = {.in = {.at = "abcdefgh", .length = 8}}; return in_of(&r); }
// expected-error@+1 {{'r' holds borrowed pointers (WEAVEC_BORROWED fields), and cannot be stored where it outlives the call [weavec-safe:escape]}}
void c5(struct piece *out) { char text[8] = "abc"; struct source r = {.in = {.at = text, .length = 8}}; *out = in_of(&r); }
static struct piece via_copy(struct source *r) { struct source copy = *r; return in_of(&copy); }
void c6(struct query *q, struct source *WEAVEC_KEPT_BY(q) r) { q->name = via_copy(r); }
// expected-error@+1 {{'r' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
void c7(struct query *q, struct source *r) { q->name = via_copy(r); }
