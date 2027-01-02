// RFC 0043 amendment 54: a mapping is an owner that 'munmap' releases, and
// one equal to a number made a pointer (MAP_FAILED) holds none.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cc -O2 -fweavec-safe -DRUN %s -o %t && %t
#include <fcntl.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <weavec.h>

struct file {
  unsigned char *WEAVEC_OWNED WEAVEC_COUNTED_BY(size) bytes;
  size_t size;
};

int file_open(struct file *f, const char *path) {
  int fd = open(path, O_RDONLY);
  if (fd < 0)
    return -1;
  struct stat st;
  if (fstat(fd, &st) != 0 || st.st_size == 0) {
    close(fd);
    return -1;
  }
  size_t size = (size_t)st.st_size;
  unsigned char *p = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (p == MAP_FAILED)
    return -1;
  if (f->bytes)
    abort();
  f->bytes = p;
  f->size = size;
  return 0;
}
void file_close(struct file *WEAVEC_DROPS f) {
  if (f->bytes)
    munmap(f->bytes, f->size);
  f->bytes = NULL;
  f->size = 0;
}
// A local, and a function that only reads the mapping.
static unsigned total(const unsigned char *WEAVEC_COUNTED_BY(n) p, size_t n) {
  unsigned sum = 0;
  for (size_t i = 0; i < n; i++)
    sum += p[i];
  return sum;
}
unsigned sum(size_t n) {
  unsigned char *p = mmap(NULL, n, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (MAP_FAILED != p) {
    p[0] = 7;
    unsigned s = total(p, n);
    munmap(p, n);
    return s;
  }
  return 0;
}
void *WEAVEC_OWNED anonymous(size_t n) {
  void *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS,
                 -1, 0);
  if (p == MAP_FAILED)
    return NULL;
  return p;
}

// One of two, which the program tells apart itself.
char *WEAVEC_OWNED either(size_t n, int map) {
  char *p = map ? mmap(NULL, n, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0)
                : malloc(n);
  if (p == MAP_FAILED)
    return NULL;
  if (n > 100) {
    if (map)
      munmap(p, n);
    else
      free(p);
    return NULL;
  }
  return p;
}

#ifdef RUN
int main(int argc, char **argv) {
  struct file f = {0};
  if (argc < 1 || file_open(&f, argv[0]) != 0)
    return 1;
  int elf = f.bytes[1] == 'E' || f.bytes[0] == 0xcf;
  file_close(&f);
  void *p = anonymous(4096);
  if (!p)
    return 2;
  munmap(p, 4096);
  return !elf || sum(4096) != 7;
}
#else
void leaked(size_t n) {
  void *p = mmap(NULL, n, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED)
    return;
} // expected-error {{'p' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
int leaked_early(size_t n, int stop) {
  char *p = mmap(NULL, n, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED)
    return -1;
  if (stop)
    return 0; // expected-error {{returning while 'p' may still own its block [weavec-safe:owner-leak]}}
  munmap(p, n);
  return 1;
}
void not_compared(size_t n) {
  char *p = mmap(NULL, n, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p != MAP_FAILED)
    return; // expected-error {{returning while 'p' may still own its block}}
}
int used_after(size_t n) {
  char *p = mmap(NULL, n, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED)
    return -1;
  munmap(p, n);
  return p[0]; // expected-error {{'p' is used after it was released by 'munmap' [weavec-safe:owner-moved]}}
}
void twice(size_t n) {
  char *p = mmap(NULL, n, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED)
    return;
  munmap(p, n);
  munmap(p, n); // expected-error {{'p' is used after it was released by 'munmap'}}
}
// What releases what.
void freed(size_t n) {
  void *p = mmap(NULL, n, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED)
    return;
  free(p); // expected-error {{'p' is from 'mmap', and 'free' does not release it [weavec-safe:owner-source]}}
}
void grown(size_t n) {
  void *p = mmap(NULL, n, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED)
    return;
  void *q = realloc(p, 2 * n); // expected-error {{'p' is from 'mmap', and 'realloc' does not release it}}
  free(q);
} // expected-error {{'p' goes out of scope while it may still own its block}}
void unmapped(void) {
  char *p = malloc(4096);
  if (p)
    munmap(p, 4096); // expected-error {{'p' is from 'malloc', and 'munmap' does not release it [weavec-safe:owner-source]}}
}
// Null is not the number, and the number is not null.
void still_owns(struct file *WEAVEC_DROPS f) {
  if (f->bytes == MAP_FAILED)
    return;
  f->bytes = NULL; // expected-error {{'f->bytes' is assigned over while it may still own its block}}
  f->size = 0;
}
#endif
