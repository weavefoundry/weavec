// RFC 0058 amendment 20: a mark writes no memory that a guard reads: the
// guard of what a loop loads each time is made once, before it, though the loop
// stores pointers.
// RUN: %weavec_cc -O2 -S -emit-llvm %s -o - | FileCheck %s
struct list {
  struct list *next;
};
struct table {
  unsigned long size;
  struct list **buckets;
};

// The one range is the elements', not that of the member that points to them.
// CHECK-LABEL: define {{.*}}@table_fill(
// CHECK: call i32 @__weavec_rt_range_ok
// CHECK-NOT: call i32 @__weavec_rt_range_ok
// CHECK: ret void
void table_fill(struct table *table, struct list *items) {
  for (unsigned long i = 0; i < table->size; i++)
    table->buckets[i] = &items[i];
}
