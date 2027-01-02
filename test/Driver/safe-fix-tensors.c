// Tensors with reference counts, whose operations give new ones that hold
// shares of their operands (RFC 0061, amendment 106; RFC 0066, amendment
// 11).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/graph.c %t/main.c %t/tensor.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/tensor.h --check-prefix=TENSOR_H
// RUN: %weavec_cc -O1 -fno-weavec %t/graph.c %t/main.c %t/tensor.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/graph.c %t/main.c %t/tensor.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}0 3.21{{$}}
// OUT-NEXT: {{^}}50 0.00{{$}}
// OUT-NEXT: {{^}}100 0.00{{$}}
// OUT-NEXT: {{^}}150 0.00{{$}}
// OUT-NEXT: {{^}}199 0.00{{$}}
// OUT-NEXT: {{^}}1.0{{$}}
// TENSOR_H: int WEAVEC_REFCOUNT refs;
// TENSOR_H: struct tensor *WEAVEC_OWNED *WEAVEC_OWNED from;
// TENSOR_H: tensor *WEAVEC_OWNED tensor_mul(tensor *WEAVEC_PRESERVES a, tensor *WEAVEC_PRESERVES b);
//--- tensor.h
#ifndef TENSOR_H
#define TENSOR_H
#include <stdbool.h>
#include <stddef.h>
struct tensor;
/* How an operation passes the gradient of its result on. */
typedef void (*backward_fn)(struct tensor *out);
typedef struct tensor {
  int refs;
  size_t rows, cols;
  float *data;
  float *grad;
  struct tensor **from;
  size_t nfrom;
  backward_fn backward;
  float scale;
  bool seen;
} tensor;
tensor *tensor_new(size_t rows, size_t cols);
tensor *tensor_of(size_t rows, size_t cols, const float *values);
tensor *tensor_ref(tensor *t);
void tensor_unref(tensor *t);
tensor *tensor_add(tensor *a, tensor *b);
tensor *tensor_mul(tensor *a, tensor *b);
tensor *tensor_dot(tensor *a, tensor *b);
tensor *tensor_scale(tensor *a, float by);
tensor *tensor_relu(tensor *a);
tensor *tensor_sum(tensor *a);
bool tensor_backward(tensor *loss);
void tensor_step(tensor *t, float rate);
#endif
//--- graph.c
#include "tensor.h"
#include <stdlib.h>
typedef struct order {
  tensor **items;
  size_t len, cap;
} order;
static bool order_add(order *o, tensor *t) {
  if (o->len == o->cap) {
    size_t cap = o->cap ? o->cap * 2 : 8;
    tensor **items = realloc(o->items, cap * sizeof *items);
    if (!items)
      return false;
    o->items = items;
    o->cap = cap;
  }
  o->items[o->len++] = t;
  return true;
}
static bool visit(order *o, tensor *t) {
  if (t->seen)
    return true;
  t->seen = true;
  for (size_t i = 0; i < t->nfrom; i++)
    if (!visit(o, t->from[i]))
      return false;
  return order_add(o, t);
}
bool tensor_backward(tensor *loss) {
  order o = {0};
  bool ok = visit(&o, loss);
  for (size_t i = 0; i < o.len; i++) {
    o.items[i]->seen = false;
    for (size_t k = 0; k < o.items[i]->rows * o.items[i]->cols; k++)
      o.items[i]->grad[k] = 0;
  }
  if (ok) {
    loss->grad[0] = 1;
    for (size_t i = o.len; i-- > 0;)
      if (o.items[i]->backward)
        o.items[i]->backward(o.items[i]);
  }
  free(o.items);
  return ok;
}
void tensor_step(tensor *t, float rate) {
  for (size_t i = 0; i < t->rows * t->cols; i++)
    t->data[i] -= rate * t->grad[i];
}
//--- main.c
#include "tensor.h"
#include <stdio.h>
#include <stdlib.h>
typedef struct layer {
  tensor *weights, *bias;
  struct layer *next;
} layer;
static layer *layer_new(size_t in, size_t out, layer *next) {
  layer *l = calloc(1, sizeof *l);
  if (!l)
    return NULL;
  l->weights = tensor_new(in, out);
  l->bias = tensor_new(1, out);
  if (!l->weights || !l->bias) {
    tensor_unref(l->weights);
    tensor_unref(l->bias);
    free(l);
    return NULL;
  }
  for (size_t i = 0; i < in * out; i++)
    l->weights->data[i] = (float)((i * 7 + 3) % 5) / 5.0f - 0.3f;
  l->next = next;
  return l;
}
static void net_free(layer *l) {
  while (l) {
    layer *next = l->next;
    tensor_unref(l->weights);
    tensor_unref(l->bias);
    free(l);
    l = next;
  }
}
static tensor *forward(const layer *net, tensor *x) {
  tensor *at = tensor_ref(x);
  for (const layer *l = net; l; l = l->next) {
    tensor *product = tensor_dot(at, l->weights);
    tensor_unref(at);
    tensor *sum = tensor_add(product, l->bias);
    tensor_unref(product);
    if (l->next) {
      at = tensor_relu(sum);
      tensor_unref(sum);
    } else {
      at = sum;
    }
  }
  return at;
}
static tensor *error_of(tensor *got, float want) {
  tensor *minus = tensor_of(1, 1, &(float){-want});
  tensor *d = tensor_add(got, minus);
  tensor *square = tensor_mul(d, d);
  tensor *loss = tensor_sum(square);
  tensor_unref(minus);
  tensor_unref(d);
  tensor_unref(square);
  return loss;
}
int main(void) {
  layer *net = layer_new(4, 1, NULL);
  if (!net)
    return 1;
  layer *first = layer_new(2, 4, net);
  if (!first) {
    net_free(net);
    return 1;
  }
  net = first;
  static const float inputs[4][2] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}};
  static const float wants[4] = {0, 1, 1, 2};
  for (int round = 0; round < 200; round++) {
    float total = 0;
    for (int i = 0; i < 4; i++) {
      tensor *x = tensor_of(1, 2, inputs[i]);
      tensor *y = forward(net, x);
      tensor *loss = error_of(y, wants[i]);
      if (loss && tensor_backward(loss)) {
        total += loss->data[0];
        for (layer *l = net; l; l = l->next) {
          tensor_step(l->weights, 0.05f);
          tensor_step(l->bias, 0.05f);
        }
      }
      tensor_unref(loss);
      tensor_unref(y);
      tensor_unref(x);
    }
    if (round % 50 == 0 || round == 199)
      printf("%d %.2f\n", round, total);
  }
  tensor *x = tensor_of(1, 2, (float[]){1, 1});
  tensor *half = tensor_scale(x, 0.5f);
  tensor *y = forward(net, half);
  printf("%.1f\n", y ? y->data[0] : -1.0f);
  tensor_unref(y);
  tensor_unref(half);
  tensor_unref(x);
  net_free(net);
  return 0;
}
//--- tensor.c
#include "tensor.h"
#include <stdlib.h>
#include <string.h>
tensor *tensor_new(size_t rows, size_t cols) {
  tensor *t = calloc(1, sizeof *t);
  if (!t)
    return NULL;
  t->refs = 1;
  t->rows = rows;
  t->cols = cols;
  t->data = calloc(rows * cols, sizeof *t->data);
  t->grad = calloc(rows * cols, sizeof *t->grad);
  if (!t->data || !t->grad) {
    tensor_unref(t);
    return NULL;
  }
  return t;
}
tensor *tensor_of(size_t rows, size_t cols, const float *values) {
  tensor *t = tensor_new(rows, cols);
  if (t)
    for (size_t i = 0; i < rows * cols; i++)
      t->data[i] = values[i];
  return t;
}
tensor *tensor_ref(tensor *t) {
  if (t)
    t->refs++;
  return t;
}
void tensor_unref(tensor *t) {
  if (!t || --t->refs > 0)
    return;
  for (size_t i = 0; i < t->nfrom; i++)
    tensor_unref(t->from[i]);
  free(t->from);
  free(t->data);
  free(t->grad);
  free(t);
}
/* A result of `n` operands, each of which it keeps. */
static tensor *result(size_t rows, size_t cols, backward_fn backward, size_t n,
                      tensor *a, tensor *b) {
  tensor *t = tensor_new(rows, cols);
  if (!t)
    return NULL;
  t->from = calloc(n, sizeof *t->from);
  if (!t->from) {
    tensor_unref(t);
    return NULL;
  }
  t->nfrom = n;
  t->from[0] = tensor_ref(a);
  if (n > 1)
    t->from[1] = tensor_ref(b);
  t->backward = backward;
  return t;
}
static void add_back(tensor *out) {
  tensor *a = out->from[0], *b = out->from[1];
  for (size_t i = 0; i < out->rows * out->cols; i++) {
    a->grad[i] += out->grad[i];
    b->grad[i] += out->grad[i];
  }
}
tensor *tensor_add(tensor *a, tensor *b) {
  if (!a || !b || a->rows != b->rows || a->cols != b->cols)
    return NULL;
  tensor *out = result(a->rows, a->cols, add_back, 2, a, b);
  if (!out)
    return NULL;
  for (size_t i = 0; i < out->rows * out->cols; i++)
    out->data[i] = a->data[i] + b->data[i];
  return out;
}
static void mul_back(tensor *out) {
  tensor *a = out->from[0], *b = out->from[1];
  for (size_t i = 0; i < out->rows * out->cols; i++) {
    a->grad[i] += out->grad[i] * b->data[i];
    b->grad[i] += out->grad[i] * a->data[i];
  }
}
tensor *tensor_mul(tensor *a, tensor *b) {
  if (!a || !b || a->rows != b->rows || a->cols != b->cols)
    return NULL;
  tensor *out = result(a->rows, a->cols, mul_back, 2, a, b);
  if (!out)
    return NULL;
  for (size_t i = 0; i < out->rows * out->cols; i++)
    out->data[i] = a->data[i] * b->data[i];
  return out;
}
static void dot_back(tensor *out) {
  tensor *a = out->from[0], *b = out->from[1];
  for (size_t i = 0; i < a->rows; i++)
    for (size_t j = 0; j < b->cols; j++)
      for (size_t k = 0; k < a->cols; k++) {
        float g = out->grad[i * out->cols + j];
        a->grad[i * a->cols + k] += g * b->data[k * b->cols + j];
        b->grad[k * b->cols + j] += g * a->data[i * a->cols + k];
      }
}
tensor *tensor_dot(tensor *a, tensor *b) {
  if (!a || !b || a->cols != b->rows)
    return NULL;
  tensor *out = result(a->rows, b->cols, dot_back, 2, a, b);
  if (!out)
    return NULL;
  for (size_t i = 0; i < a->rows; i++)
    for (size_t j = 0; j < b->cols; j++)
      for (size_t k = 0; k < a->cols; k++)
        out->data[i * out->cols + j] +=
            a->data[i * a->cols + k] * b->data[k * b->cols + j];
  return out;
}
static void scale_back(tensor *out) {
  for (size_t i = 0; i < out->rows * out->cols; i++)
    out->from[0]->grad[i] += out->grad[i] * out->scale;
}
tensor *tensor_scale(tensor *a, float by) {
  if (!a)
    return NULL;
  tensor *out = result(a->rows, a->cols, scale_back, 1, a, NULL);
  if (!out)
    return NULL;
  out->scale = by;
  for (size_t i = 0; i < out->rows * out->cols; i++)
    out->data[i] = a->data[i] * by;
  return out;
}
static void relu_back(tensor *out) {
  tensor *a = out->from[0];
  for (size_t i = 0; i < out->rows * out->cols; i++)
    if (a->data[i] > 0)
      a->grad[i] += out->grad[i];
}
tensor *tensor_relu(tensor *a) {
  if (!a)
    return NULL;
  tensor *out = result(a->rows, a->cols, relu_back, 1, a, NULL);
  if (!out)
    return NULL;
  for (size_t i = 0; i < out->rows * out->cols; i++)
    out->data[i] = a->data[i] > 0 ? a->data[i] : 0;
  return out;
}
static void sum_back(tensor *out) {
  tensor *a = out->from[0];
  for (size_t i = 0; i < a->rows * a->cols; i++)
    a->grad[i] += out->grad[0];
}
tensor *tensor_sum(tensor *a) {
  if (!a)
    return NULL;
  tensor *out = result(1, 1, sum_back, 1, a, NULL);
  if (!out)
    return NULL;
  for (size_t i = 0; i < a->rows * a->cols; i++)
    out->data[0] += a->data[i];
  return out;
}
