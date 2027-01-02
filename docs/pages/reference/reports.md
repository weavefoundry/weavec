---
title: Reports
description: Every kind of report a WeaveC program can stop with, an example of its first line, what usually causes it, and the JSON form for tools.
lead: Every kind of failure, what its first line looks like, and where to look for the cause.
---

For how to read a whole report from top to bottom, see [Read a report](/guides/reports/).

The first line always has the same form: the kind, the source location, and what happened there. `heap` in a kind's name means a block from `malloc` or `new`, `stack` a local, and `global` a global or static variable.

## Outside an object

### `heap-buffer-overflow`

```text
weavec: heap-buffer-overflow at hbo.c:2:74: write of 4 bytes at 0x76ee80000010
```

The access is past the end of a heap block, or it started from a pointer into one block and landed in another. Look for a length or an index that is too large, a size counted in elements where `malloc` wanted bytes, or a string with no room for its terminator.

A block is exactly as large as the program asked for. The spare bytes other allocators leave after it are not there to use.

### `stack-buffer-overflow`

```text
weavec: stack-buffer-overflow at sbo.c:1:69: write of 1 bytes at 0x7ffc10d424a8
```

The access left a local variable. The report names the local, the function it belongs to, and the locals around it:

```text
weavec: 0x7ffc10d424a8 is 0 bytes after 'name' (8 bytes at offset 64) in the frame of main (thread T0), whose locals are:
    [64, 72) 'name'
```

### `dynamic-stack-buffer-overflow`

The same, for a variable-length array or an `alloca` block.

### `global-buffer-overflow`

```text
weavec: global-buffer-overflow at gbo.c:2:40: read of 4 bytes at 0x564a19782050
```

The access left a global or static variable. The report names it and the file that defines it, with the line when that file was compiled with `-g`.

### `index-out-of-bounds`

```text
weavec: index-out-of-bounds at ioob.c:2:41: index 4
```

An index is outside an array whose size its type declares. Inner bounds count too: `m[0][5]` in `int m[4][4]` stops here even though it is inside `m`.

### `intra-object-overflow`

```text
weavec: intra-object-overflow at f.c:10:5: write of 12 bytes at 0x7ffeeba5ebe4
```

A library call wrote past the field or the object it was given, into something else that the program may use. `strcpy`, `sprintf` and their relatives are held to the field, unless it is the last one in its struct. `memcpy` and `memset` are held to the whole struct, since code often copies several fields at once. In safe code they are held to the field too.

### `container-overflow`

```text
weavec: container-overflow at cont.cpp:2:95: read of 4 bytes at 0x771a0000006c
```

The access is inside a `std::vector`'s or `std::deque`'s memory, but past its last element. Look for a pointer or an index used without checking `size()`.

It can be false when code that WeaveC did not compile changed the container's size. Rebuild that code, or set `WEAVEC_RT_CONTAINERS=0`.

### `library-assertion`

```text
weavec: library-assertion at lib.cpp:2:46: __n < this->size()
```

One of the C++ standard library's own checks failed, such as `operator[]` or `front()` on an empty container. The text after the location is the library's.

### `pointer-out-of-bounds`

```text
weavec: pointer-out-of-bounds at get.c:2:79: read of 4 bytes at 0x7ffdc0a9b1b0
```

In a [safe function](/guides/safe-c/bounds/), an access is outside the bounds of the pointer it came from. When the pointer declares no bound, the report says where the bound was found.

### `bounds-conversion`

```text
weavec: bounds-conversion at vec.c:12:10: needs 20 bytes at 0x76dd80000000
```

A safe function stored, passed or returned a pointer to fewer elements than the destination declares. Look for a count that was updated before its pointer, or the reverse.

`0x76be80000020 is outside the object it was made from` in place of `needs …` means that the pointer was moved past the end of its object, or before its start, and then stored, passed or returned.

### `unterminated-string`

```text
weavec: unterminated-string at unterm.c:3:72: read of 5 bytes at 0x779380000000
```

A function that reads a string reached the end of the object without finding a zero byte. `strncpy` and `memcpy` are the usual sources.

### `foreign-overflow`

<!-- since 0.26.0 -->

Version %VERSION% does not report this.
<!-- /since -->

```text
weavec: foreign-overflow at main.c:31:10: 'lib_fill' wrote past the 16 bytes its contract gives argument 1, at 0x16fdff240
```

A function WeaveC did not compile wrote more than [its contract](/guides/foreign-code/) allows. Either the contract or the function is wrong. This is found when the call returns, in checked builds and under `verify`.

## After its lifetime

### `heap-use-after-free`

```text
weavec: heap-use-after-free at huaf.c:2:54: read of 4 bytes at 0x776800000004
```

The access is to a block that was freed. The report has the stack that freed it and the stack that allocated it. Look for a second pointer to the block that the code calling `free` does not know about, or a pointer kept across a `realloc` that moved it.

### `stack-use-after-scope`

```text
weavec: stack-use-after-scope at scope.c:1:55: read of 4 bytes at 0x7ffe40825700
```

The access is to a local whose block has ended, through a pointer that outlived it.

### `stack-use-after-return`

```text
weavec: stack-use-after-return at r.c:6:25: read of 4 bytes at 0x7ffd587630a0
```

The access is to a local of a function that has returned. Look for a function that returns or stores the address of one of its own locals. The report usually cannot name the local, because its frame has been overwritten by then.

### `use-after-poison`

```text
weavec: use-after-poison at poison.c:3:87: read of 1 bytes at 0x769f00000028
```

The program marked these bytes off limits with AddressSanitizer's interface, usually in a pool or an arena allocator. Read it as a use after free of the pool's object.

### `stack-escape`

```text
weavec: stack-escape at stack.cpp:7:3: result of 'worst()' points into its own frame at 0x7ffd587630a0
```

A safe function was about to return a pointer to its own local. Return the object by value, allocate it, or take it as a parameter.

<!-- since 0.26.0 -->

Version %VERSION% also stops a caller that is not safe when it passes the address of a local for a `WEAVEC_ESCAPES` parameter.

<!-- /since -->

## Bad releases

These stop the program in every mode, and in code WeaveC did not compile too.

### `double-free`

```text
weavec: double-free at df.c:2:47: free of 0x773a00000000
```

The block was already freed. The report has the stack of the first `free` as well as this one.

### `invalid-free`

```text
weavec: invalid-free at inv.c:2:38: free of 0x76b880000001: inside the 8-byte heap block at 0x76b880000000
weavec: invalid-free at inv2.c:2:46: free of 0x7ffeebbbcf80: not heap memory
```

The address is not the start of a live block: a pointer that was advanced since `malloc` returned it, or a local, a global, or memory from another allocator. `munmap` of memory of the heap is an `invalid-free` too.

### `alloc-release-mismatch`

```text
weavec: alloc-release-mismatch at mism.cpp:1:34: operator delete of 0x770000000000: allocated by operator new[]
weavec: alloc-release-mismatch at size.cpp:2:36: operator delete of 0x76af80000060: size 4 for a 32-byte block
```

The block was freed with the wrong form: `delete` for `new[]`, `free` for `new`, or `delete` for `malloc`. A wrong size means an object was deleted through a base class with no virtual destructor.

### `release-while-shared`

<!-- since 0.26.0 -->

Version %VERSION% does not report this.

<!-- /since -->

```text
weavec: release-while-shared at pool.c:88:3: free of 0x7739bc4a0000: a thread that was started with it still runs
```

The program freed a block that it had given to `pthread_create` or `thrd_create`, and the thread has not ended. Join the thread before the block is freed, or give the thread a block of its own. The rule [`thread-lent`](/reference/rules/#thread-lent) finds this when it compiles, where one function starts the thread and frees the block.

### `use-while-shared`

```text
weavec: use-while-shared at main.c:18:5: 'verbose' is changed while another thread runs
```

Safe code changed a global that threads read, or used one that a lock guards without that lock, and a thread that safe code started has not ended. Do it before the thread is started or after it is joined, or take the lock.

`'setenv' is called while another thread runs` is about a function of the C library that changes what others read: `setlocale`, `setenv`, `unsetenv` and `putenv`. Call these before the first thread starts, whatever starts it. See [globals and threads](/guides/safe-c/threads/#globals).

### `overlap-while-shared`

```text
weavec: overlap-while-shared at sort.c:27:7: 'data' reaches into what another thread was given as 'data'
```

Safe code gave a thread, or a function that it called while a thread ran, a part of an array that overlaps the part of another thread that was not joined yet, and one of the two may write it. The names are those of the members that point to the parts. Check where each part begins and its count, or join the other thread first. If both only read, make the members pointers to `const`. See [parts of one array](/guides/safe-c/threads/#give-a-thread-something-to-work-on).

## Invalid pointers and values

### `null-dereference`

```text
weavec: null-dereference at null.c:2:34: read of 4 bytes at 0x4
```

The access is through a null pointer. The address is the offset of the field, so `0x4` here is the second `int` of a struct. Anything in the lowest 64 KiB is reported this way, and so is any element of an array that is a null pointer.

### `bad-cast`

```text
weavec: bad-cast at cast.c:4:58: 0x772f80000000 is not a 'struct circle'
```

A safe function converted a pointer to a type, and there is no object of that type at the address. The next line says what is there. The usual causes:

- The object is of another type: a tag or a callback's `void *` belongs to something else.
- The block is too small for the type, or was allocated for another one.
- The memory is a part of a static `char` array that an allocator of the program gives out. Take it from `malloc` once instead: a heap block that nothing was stored in has no type yet, and its parts take the types they are used as.

### `iterator-end`

```text
weavec: iterator-end at names.cpp:14:20: an iterator at the end of its container is read through (at 0x7ffd3a1050c0)
```

Safe C++ read an element through an iterator of a `std::list`, a `std::map`, a `std::set` or another container that keeps each element in a block of its own, and there is no element at the address. The next line says what is there: the container itself, for its end, or a block that was released. Compare the iterator with `end()` first. Many of these are [errors when the program compiles](/reference/rules/iterator-end/).

An iterator of a `std::vector`, a `std::string` or a `std::span` that is past the elements is a `heap-buffer-overflow`, or the report for the memory that it is in.

### `union-member`

```text
weavec: union-member at value.c:3:57: 'real' read while 'kind' is 0
```

A safe function used a member of a [tagged union](/guides/safe-c/variants/) while its tag said another member was stored.

```text
weavec: union-member at value.c:41:11: a union changes while the call at value.c:67 uses a member of it
```

A call was given the address of a member, such as `&v->as.list`, and has not returned. Something it called stored another tag in the same value, or a whole new value.

<!-- since 0.26.0 -->

Version %VERSION% does not report the second one.

<!-- /since -->

### `owner-leak`

<!-- since 0.26.0 -->

Version %VERSION% does not report this.

<!-- /since -->

```text
weavec: owner-leak at queue.c:14:11: 'n->next' is assigned over while it owns a block
```

A safe function assigned a link from one node to another, such as `n->next = l->head;` or `last->next = n;`, but the link still owned a node, which nothing would release any more. Take that node out first, or release it. The next line is the block that would be lost.

```text
weavec: owner-leak at list.c:30:3: 'n' is released while 'n->next' owns a block
```

`free(n);` releases a node whose link still owns the rest of the list. Release that first, or take the node out and clear its link: `l->head = n->next; n->next = NULL;`.

```text
weavec: owner-leak at queue.c:21:16: 'n' is taken out of 'l->head', which owns another block
```

`l->head = n->next;` takes `n` out of a list, but `l->head` is not `n`: the node is in another list, was taken out before, or the list's links are wrong. See [Lists linked both ways](/guides/safe-c/ownership/#lists-linked-both-ways).

```text
weavec: owner-leak at queue.c:33:10: the loop has ended and 'q->head' still owns a block
```

`while ((j = queue_pop(q))) job_free(j);` takes everything out of `q` before `free(q)`, which needs `q->head` to be null. Here the loop ended and it was not: `queue_pop` returned null while there was something left.

### `owner-count`

```text
weavec: owner-count at object.c:12:3: 'o' is released while 'o->refs' counts 2 owners
```

A safe function freed a struct whose [count](/guides/safe-c/ownership/#blocks-with-several-owners) says that others still own it. Give the share up instead, with the function that counts down, and free the block only when the count is zero.

### `leak`

<!-- since 0.26.0 -->

Version %VERSION% does not report this.

<!-- /since -->

```text
weavec: leak at list.c:14:20: 1 block (16 bytes) of type 'struct node' is never released, and 7 blocks (64 bytes) that only it points to
```

Nothing pointed to the block any more when the program ended, and it was never freed. The place is where it was allocated. Only a program that runs with [`WEAVEC_RT_LEAKS=1`](/reference/runtime/#weavec_rt_leaks) looks for leaks. When a whole list or tree is lost, the report is of the block at its head.

### `overlapping-copy`

```text
weavec: overlapping-copy at overlap.c:3:62: write of 8 bytes at 0x774200000002
```

The source and destination of a `memcpy`, or of another function that does not allow it, overlap. Use `memmove`.

### `memory-fault`

```text
weavec: memory-fault at pc 0x55f056be616a: read at 0x7ffff0000
```

The processor stopped the access: the address was not mapped, or not writable. The runtime prints the report, and then the program dies of the signal as it would have.

### `invalid-access`

The memory is not accessible, and the runtime cannot tell what it was. An overwritten pointer is a likely cause.

## Undefined behavior in safe code

A [safe function](/guides/safe-c/) stops where C and C++ would leave the result undefined.

### `division-by-zero`

```text
weavec: division-by-zero at quot.c:2:47: division by zero
```

### `division-overflow`

```text
weavec: division-overflow at quot.c:3:47: the least 32-bit integer divided by -1
```

### `unreachable`

```text
weavec: unreachable at f.c:2:35: reached code the program says cannot be reached
```

The function reached a `__builtin_unreachable()` or `std::unreachable()`.

### `missing-return`

```text
weavec: missing-return at f.c:2:49: the function ended without returning a value
```

### `stack-exhaustion`

```text
weavec: stack-exhaustion at deep.c:2: thread T0's stack of 8176 KiB is full
```

Usually recursion with no end. Guarded code reports this one too. The program then dies of the signal the full stack raised.

## A guard that should not have been removed

A kind that follows `weavec.proven:` appears only under `-fweavec-checks=verify`. The compiler had removed a guard as unnecessary, and the guard would have failed.

In guarded code that is a bug in WeaveC: [please report it](/reference/troubleshooting/#report-a-problem). In safe code, look first at the program. The fast build believes some things that the rules cannot check, and this is what it looks like when one is false: an object kept [a pointer to another](/guides/builds/#see-the-difference) that is gone, or a guarded function broke a promise.

```text
weavec: weavec.proven: heap-buffer-overflow at main.c:12:9: read of 4 bytes at 0x76ee80000010
```

### `unmarked-reference`

<!-- since 0.26.0 -->

Version %VERSION% does not report this.
<!-- /since -->

This kind also follows `weavec.proven:`. The runtime found a pointer to a freed block that the compiler had failed to record. That is a bug in WeaveC: please [report it](https://github.com/weavefoundry/weavec/issues/new?template=bug_report.yml) with the source that caused it.

## Exit status

After most reports the program stops with a trap. A shell shows exit status 132 on x86-64 (`SIGILL`) and 133 on AArch64 and Apple silicon (`SIGTRAP`). A `memory-fault` or `stack-exhaustion` ends with the signal of the fault itself, usually `SIGSEGV`, status 139.

## JSON

With `WEAVEC_RT_REPORT_FORMAT=json` each report is one line of JSON:

```json
{
  "weavec": 49,
  "kind": "heap-buffer-overflow",
  "proven": false,
  "site": { "file": "vec.c", "line": 9, "column": 43 },
  "what": "read of 4 bytes at 0x778480000010",
  "access": { "op": "read", "width": 4, "address": "0x778480000010" },
  "thread": { "id": 0 },
  "stack": [
    { "pc": "0x558eb321d32a", "module": "/src/vec", "offset": "0x132a",
      "function": "get", "file": "vec.c", "line": 9, "column": 43, "inlined": false }
  ],
  "object": { "memory": "heap", "base": "0x778480000000", "size": 16, "type": "int",
              "state": "live", "released": null, "allocated": [ … ] }
}
```

It is broken over lines here to be readable. `weavec` is the version of the runtime's interface. It goes up when the runtime changes, even if the format does not.

| Field      | Meaning                                                                                                                                                                              |
| ---------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `kind`     | One of the kinds above                                                                                                                                                               |
| `proven`   | `true` for a `weavec.proven` report                                                                                                                                                  |
| `site`     | Where it happened. `file` is `null` when unknown, and `column` is 0 when there is none                                                                                               |
| `what`     | The text of the first line after the location                                                                                                                                        |
| `access`   | `op` is `read`, `write` or `access`, or the function of a bad release, such as `free`. Absent when the failure is not an access, such as an index, a division or a library assertion |
| `message`  | The text of a failure that is not an access, such as a library assertion or a division                                                                                               |
| `thread`   | The thread's number. The main thread is 0                                                                                                                                            |
| `stack`    | Frames, innermost first. `inlined` marks one that was inlined into the next                                                                                                          |
| `object`   | What the address is in or next to. `memory` is `heap`, `stack`, `global` or `destination`                                                                                            |
| `bounds`   | For a bound that was found: its addresses, where it came from, and the declaration without one                                                                                       |
| `contract` | For a call checked against a contract: where that is declared, or `"table"` for one of WeaveC's own                                                                                  |

A heap object has `base`, `size`, `type` when it is known, `state` (`live` or `released`) and its two stacks. A stack object has `function`, `name` and `locals`. A global has `name`, `location`, `base` and `size`.
