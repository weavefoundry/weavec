// What Darwin declares: `pthread_t` is a pointer.
#pragma once
#include <stddef.h>
typedef struct _opaque_pthread_t *pthread_t;
typedef struct _opaque_pthread_attr_t pthread_attr_t;
int pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                   void *(*start)(void *), void *argument);
int pthread_join(pthread_t thread, void **result);
void *calloc(size_t count, size_t size);
void free(void *block);
