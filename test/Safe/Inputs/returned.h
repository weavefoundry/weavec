// Declarations other files would see, which do not say that the results point
// into their parameters.
#include <stddef.h>
#include <weavec.h>

struct node { struct node *next; int v; };
struct name { char text[8]; int length; };

struct node *ret(struct node *n);
struct node *through(struct node *m);
struct node *typed(void *v, char *WEAVEC_SIZED_BY(n) b, size_t n);
const char *swapped(const char *WEAVEC_NULL_TERMINATED a WEAVEC_LIFETIMEBOUND,
                    const char *WEAVEC_NULL_TERMINATED b);
const char *array_of(struct name *n);
const char *token(char *WEAVEC_COUNTED_BY(n) line,
                  char *WEAVEC_COUNTED_BY(n) WEAVEC_ESCAPES other, size_t n);
char *filled(char *WEAVEC_COUNTED_BY(n) out, size_t n);
const char *same(const char *p);
const char *or_none(const char *p WEAVEC_LIFETIMEBOUND, int n);
