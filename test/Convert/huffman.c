// Huffman coding: a heap of nodes, a tree, encoding and decoding.
// RUN: %convert %s
/* Huffman coding: a heap of nodes, a tree, codes, encode and decode. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Node {
    unsigned long weight;
    int symbol;              /* -1 for an inner node */
    struct Node *left, *right;
} Node;

typedef struct {
    Node *items[256];
    int size;
} Heap;

typedef struct {
    uint32_t bits;
    int length;
} Code;

static Node *node_new(int symbol, unsigned long weight, Node *left, Node *right)
{
    Node *n = malloc(sizeof *n);
    if (!n) {
        perror("malloc");
        exit(1);
    }
    n->symbol = symbol;
    n->weight = weight;
    n->left = left;
    n->right = right;
    return n;
}

static void node_free(Node *n)
{
    if (!n)
        return;
    node_free(n->left);
    node_free(n->right);
    free(n);
}

static int less(const Node *a, const Node *b)
{
    return a->weight != b->weight ? a->weight < b->weight : a->symbol < b->symbol;
}

static void heap_push(Heap *h, Node *n)
{
    int i = h->size++;
    h->items[i] = n;
    while (i > 0) {
        int parent = (i - 1) / 2;
        if (!less(h->items[i], h->items[parent]))
            break;
        Node *t = h->items[i];
        h->items[i] = h->items[parent];
        h->items[parent] = t;
        i = parent;
    }
}

static Node *heap_pop(Heap *h)
{
    if (h->size == 0)
        return NULL;
    Node *top = h->items[0];
    h->items[0] = h->items[--h->size];
    h->items[h->size] = NULL;
    int i = 0;
    for (;;) {
        int left = 2 * i + 1, right = left + 1, best = i;
        if (left < h->size && less(h->items[left], h->items[best]))
            best = left;
        if (right < h->size && less(h->items[right], h->items[best]))
            best = right;
        if (best == i)
            break;
        Node *t = h->items[i];
        h->items[i] = h->items[best];
        h->items[best] = t;
        i = best;
    }
    return top;
}

static Node *build(const unsigned char *data, size_t n)
{
    unsigned long counts[256] = {0};
    for (size_t i = 0; i < n; i++)
        counts[data[i]]++;
    Heap h = {0};
    for (int s = 0; s < 256; s++)
        if (counts[s])
            heap_push(&h, node_new(s, counts[s], NULL, NULL));
    while (h.size > 1) {
        Node *a = heap_pop(&h);
        Node *b = heap_pop(&h);
        heap_push(&h, node_new(-1, a->weight + b->weight, a, b));
    }
    return heap_pop(&h);
}

static void assign(const Node *n, uint32_t bits, int length, Code codes[256])
{
    if (n->symbol >= 0) {
        codes[n->symbol].bits = bits;
        codes[n->symbol].length = length ? length : 1;
        return;
    }
    assign(n->left, bits << 1, length + 1, codes);
    assign(n->right, bits << 1 | 1, length + 1, codes);
}

static uint8_t *encode(const unsigned char *data, size_t n, const Code codes[256], size_t *nbits)
{
    size_t total = 0;
    for (size_t i = 0; i < n; i++)
        total += codes[data[i]].length;
    uint8_t *out = calloc(total / 8 + 1, 1);
    if (!out)
        return NULL;
    size_t at = 0;
    for (size_t i = 0; i < n; i++) {
        Code c = codes[data[i]];
        for (int b = c.length - 1; b >= 0; b--, at++)
            if (c.bits >> b & 1)
                out[at / 8] |= 0x80 >> (at % 8);
    }
    *nbits = total;
    return out;
}

static size_t decode(const Node *root, const uint8_t *in, size_t nbits, char *out, size_t cap)
{
    size_t n = 0;
    const Node *at = root;
    for (size_t i = 0; i < nbits && n + 1 < cap; i++) {
        int bit = in[i / 8] >> (7 - i % 8) & 1;
        if (at->symbol < 0)
            at = bit ? at->right : at->left;
        if (at->symbol >= 0) {
            out[n++] = (char)at->symbol;
            at = root;
        }
    }
    out[n] = '\0';
    return n;
}

int main(void)
{
    const char *text = "she sells sea shells by the sea shore";
    size_t n = strlen(text);
    Node *root = build((const unsigned char *)text, n);
    Code codes[256] = {{0}};
    assign(root, 0, 0, codes);
    for (int s = 0; s < 256; s++)
        if (codes[s].length) {
            printf("'%c' ", s);
            for (int b = codes[s].length - 1; b >= 0; b--)
                putchar(codes[s].bits >> b & 1 ? '1' : '0');
            putchar('\n');
        }
    size_t nbits;
    uint8_t *packed = encode((const unsigned char *)text, n, codes, &nbits);
    if (!packed) {
        node_free(root);
        return 1;
    }
    char back[64];
    decode(root, packed, nbits, back, sizeof back);
    printf("%zu bits, %zu bytes before: %s\n", nbits, n, strcmp(back, text) ? "differs" : back);
    free(packed);
    node_free(root);
    return 0;
}
