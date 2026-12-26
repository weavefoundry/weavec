// RFC 0040 §4: a trap message of several lines (libc++'s end in a newline)
// is no frame, and leaves the names of the frames after it.
// RUN: %weavec_cxx -O2 %s -o %t
// RUN: not --crash %t 2>&1 | FileCheck %s
// RUN: not --crash env WEAVEC_RT_SYMBOLIZE=0 %t > %t.log 2>&1
// RUN: %weavec symbolize %t.log | FileCheck %s
// Where the runtime knows the function's name, with its parameters.
// RUN: %weavec_cxx -O2 -rdynamic %s -o %t
// RUN: not --crash env WEAVEC_RT_SYMBOLIZE=0 %t > %t.log 2>&1
// RUN: %weavec symbolize %t.log | FileCheck %s
__attribute__((noinline)) int at(const int *p, int i, int n) {
  if (i >= n)
    __builtin_verbose_trap("libc++", "at(): index\n\nout of bounds\n");
  return p[i];
}
int main(int argc, char **) {
  int a[3] = {1, 2, 3};
  return at(a, argc + 2, 3) + 1;
}
// CHECK: weavec: library-assertion at {{.*}}trap-message-lines.cpp:13:5: at(): index
// CHECK: out of bounds
// CHECK-NEXT: #0 0x{{[0-9a-f]+}} in at(int const*, int, int) {{.*}}trap-message-lines.cpp:13
// CHECK-NEXT: #1 0x{{[0-9a-f]+}} in main {{.*}}trap-message-lines.cpp:18
