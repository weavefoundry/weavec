---
title: weavec.h
description: Every annotation in weavec.h, WeaveC's one header. Where each goes, what it means, and how it behaves under other compilers.
lead: The one header, and every annotation in it. All of them expand to nothing in other compilers, so annotated code still builds anywhere.
moved:
  safe-functions: /reference/annotations/#levels
  contracts: /reference/annotations/#foreign-code
  in-c: /reference/annotations/#c-only
keywords:
  [
    WEAVEC_ALIASED,
    WEAVEC_BORROWED,
    WEAVEC_COUNTED_BY,
    WEAVEC_COUNTED_BY_OR_NULL,
    WEAVEC_DROPS,
    WEAVEC_ENDED_BY,
    WEAVEC_ESCAPES,
    WEAVEC_FOREIGN,
    WEAVEC_FOREIGN_FIELD,
    WEAVEC_KEPT_BY,
    WEAVEC_GUARDED,
    WEAVEC_LIFETIMEBOUND,
    WEAVEC_NULL_TERMINATED,
    WEAVEC_NULL_TERMINATED_OR_NULL,
    WEAVEC_OWNED,
    WEAVEC_LOCKED,
    WEAVEC_UNSHARED,
    WEAVEC_PRESERVES,
    WEAVEC_SAFE,
    WEAVEC_SAFE_FILE,
    WEAVEC_SENDS,
    WEAVEC_SIZED_BY,
    WEAVEC_SIZED_BY_OR_NULL,
    WEAVEC_TAGGED_BY,
    WEAVEC_UNSAFE,
    WEAVEC_WHEN,
  ]
---

```c
#include <weavec.h>
```

`weavec-cc` finds the header by itself. It does not under `-fno-weavec`: add `-isystem <toolchain>/lib/weavec/include`. For other compilers, copy it into your project: it is a single file with no dependencies. `__WEAVEC__` is defined to `1` when WeaveC is compiling, and `WEAVEC_H_VERSION_MAJOR` and `WEAVEC_H_VERSION_MINOR` give the header's version.

In the tables, `T` is any type. Annotations on a pointer go after its `*`.

## Levels

Which checks a piece of code gets. See [Choose a level](/getting-started/levels/).

| Annotation         | Where                                           | What it does                                                                                                                                                                    |
| ------------------ | ----------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `WEAVEC_SAFE_FILE` | Once, after the includes                        | Makes every function defined below it in the file [safe](/guides/safe-c/). It does not reach the headers the file includes                                                      |
| `WEAVEC_SAFE`      | Before a function, or after `class` or `struct` | Makes that function safe, or every member function of the class. On a declaration, it says that the definition is safe. If it is not, a link with safe code that calls it fails |
| `WEAVEC_GUARDED`   | The same places                                 | Keeps the function or class guarded in a safe file                                                                                                                              |
| `WEAVEC_UNSAFE`    | Before a function or a block                    | Leaves its accesses [unchecked](/guides/unsafe/). Safe functions cannot contain an unsafe block                                                                                 |

`__attribute__((no_sanitize("address")))` on a function has the effect of `WEAVEC_UNSAFE`.

## Bounds

How far a pointer reaches. Use them on parameters, results, fields and globals. See [Bounds](/guides/safe-c/bounds/).

| Annotation                       | The pointer reaches                                       |
| -------------------------------- | --------------------------------------------------------- |
| `T *WEAVEC_COUNTED_BY(n) p`      | `n` elements                                              |
| `void *WEAVEC_SIZED_BY(n) p`     | `n` bytes                                                 |
| `T *WEAVEC_ENDED_BY(end) p`      | The elements before `end`, which is an end as well        |
| `char *WEAVEC_NULL_TERMINATED p` | A string, with its zero byte                              |
| `T *WEAVEC_COUNTED_BY(0) p`      | No element. It is an end, to compare with and not to read |

`n` names an integer parameter or a field of the same struct, or is a constant: a number, a macro, an enumerator that is declared at file scope, or an expression of these (`ROWS * COLS`). Where the pointer may be null, use `WEAVEC_COUNTED_BY_OR_NULL`, `WEAVEC_SIZED_BY_OR_NULL` or `WEAVEC_NULL_TERMINATED_OR_NULL`. A result or a field may always be null. A parameter that is `WEAVEC_NULL_TERMINATED` may be if the function tests it for null.

Every declaration of a function has to give the same bounds, and in C++ every override as well. Clang's `counted_by`, `sized_by` and their `_or_null` forms on struct fields mean the same as these.

## Lifetimes

What happens to a pointer after a call. See [Ownership](/guides/safe-c/ownership/) for C and [Borrows](/guides/safe-cxx/borrows/) for C++.

| Annotation                  | Where                     | Meaning                                                                                                                                                                                                                                                           |
| --------------------------- | ------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `T *WEAVEC_ESCAPES p`       | Parameter                 | The function may keep `p` after it returns                                                                                                                                                                                                                        |
| `T *WEAVEC_KEPT_BY(s) p`    | Parameter, C              | The function keeps `p` in a `WEAVEC_BORROWED` member of what the parameter `s` points to, and nowhere else; repeated, in each one that it names. On a struct given by value (`struct source WEAVEC_KEPT_BY(d) from`), what its `WEAVEC_BORROWED` members point to |
| `void f() WEAVEC_ESCAPES;`  | Member function, C++      | The function may keep `this`                                                                                                                                                                                                                                      |
| `T *p WEAVEC_LIFETIMEBOUND` | Parameter, after its name | The result may point into `p`                                                                                                                                                                                                                                     |
| `T *WEAVEC_BORROWED p`      | Field                     | The field holds a borrowed pointer, so its struct must not outlive what it points to                                                                                                                                                                              |
| `T *WEAVEC_BORROWED *p`     | Parameter or field, C     | The pointers that `p` points to are borrowed: a function keeps none of them, and a struct that owns such an array must not outlive what they point to. `T *WEAVEC_BORROWED v[N]` says it of a field that is an array                                              |

In C++, a view passed by value takes two of these. `std::string_view WEAVEC_ESCAPES text` says that a virtual function keeps the view, and `std::string_view WEAVEC_BORROWED text` that a function keeps nothing of it, and returns nothing that points into it. The second may also stand on a reference: `const Options &WEAVEC_BORROWED options`, and on a parameter of a constructor. See [functions that keep nothing of a view](/reference/rules/escape/#functions-that-keep-nothing-of-a-view).

After a member function's parameter list, `WEAVEC_BORROWED` says that the function keeps nothing of its object, and that a view which it returns by value is not of the object either, but of what the object refers to, or of an argument: `Token next() WEAVEC_BORROWED;`, whose text is of the lexer's source. On a reference or a pointer to an object of a `WEAVEC_ALIASED` class, it says that the function doesn't keep its address. The compiler checks both in the function's body, and in the functions that override it.

<!-- since 0.26.0 -->

Version %VERSION% does not have the second, and takes a view given to a virtual function to be kept.

<!-- /since -->

`WEAVEC_LIFETIMEBOUND` is Clang's `lifetimebound`. To say it of the object of a C++ member function, write it after the parameter list: `std::unique_ptr<Task> task() const WEAVEC_LIFETIMEBOUND;`. A C function that no header declares does not need it: the compiler reads it from the body.

## C only

Who frees a block. In C++, an owner is an object such as a `std::unique_ptr`, and these are errors in safe code.

| Annotation          | Where                            | Meaning                                                                                                                                                                                                                                                   |
| ------------------- | -------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `T *WEAVEC_OWNED p` | Result                           | The caller has to release it                                                                                                                                                                                                                              |
|                     | Parameter                        | The function takes it over                                                                                                                                                                                                                                |
|                     | Parameter, with `WEAVEC_ESCAPES` | The function takes it over and stores it below another argument, so that the caller can go on using it                                                                                                                                                    |
|                     | Field, element, global or local  | This pointer is responsible for the block                                                                                                                                                                                                                 |
| `T *WEAVEC_DROPS p` | Parameter                        | The function releases every owner inside `*p` and leaves them null, but not `p` itself. This is the destructor of a struct that the caller keeps. On a pointer to an owner, `T *WEAVEC_OWNED *WEAVEC_DROPS p`, it releases what `*p` owns and leaves null |

<!-- since 0.26.0 -->

Version %VERSION% has none of these.

<!-- /since -->

| Annotation                                 | Where                        | Meaning                                                                                                                                                               |
| ------------------------------------------ | ---------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `T *WEAVEC_OWNED_IF(return == 0) p`        | Parameter                    | The function takes the block with these results, and leaves it to the caller with the others                                                                          |
| `T *WEAVEC_OWNED_IF(return == 0) *out`     | What a parameter points to   | The function leaves a block in `*out` with these results, and nothing with the others                                                                                 |
| `struct T WEAVEC_OWNED_IF(return != 0) *p` | Struct a parameter points to | The function leaves blocks in the struct with these results, and nothing with the others                                                                              |
| `struct T WEAVEC_OWNED_IF(return) t`       | Parameter                    | The function takes what the struct owns with these results, and leaves it to the caller with the others                                                               |
| `T *WEAVEC_LOCKED p`                       | Parameter                    | The caller holds the lock of `*p`. See [threads in C](/guides/safe-c/threads/). `weavec fix` writes it                                                                |
| `T *WEAVEC_UNSHARED p`                     | Parameter                    | No other thread has `*p`: for a function that makes or destroys its lock. `weavec fix` writes it                                                                      |
| `T *WEAVEC_PRESERVES p`                    | Parameter                    | The function releases nothing that `*p` owns but arrays of pointers, which it may move, so that its callers keep their pointers into the rest. `weavec fix` writes it |

| Annotation                   | Where                                  | Meaning                                                                                                |
| ---------------------------- | -------------------------------------- | ------------------------------------------------------------------------------------------------------ |
| `int WEAVEC_REFCOUNT refs`   | Member of a struct, an integer         | It counts the struct's owners. Each `WEAVEC_OWNED` pointer to the struct is one share of the block     |
| `T *WEAVEC_SHARES p`         | Parameter that points to such a struct | The function counts one more share, which the caller has when it returns                               |
| `struct T WEAVEC_BORROWED v` | Parameter that is a struct with owners | The caller keeps the owners. Without it, a struct passed by value takes them with it                   |
| `struct WEAVEC_ALIASED T`    | After `struct`                         | Other objects keep pointers to a `struct T`, and no call ends one. Also for structs that contain a `T` |

See [blocks with several owners](/guides/safe-c/ownership/#blocks-with-several-owners), [structs that hold owners](/guides/safe-c/ownership/#structs-that-hold-owners) and [a collected heap](/guides/safe-c/ownership/#a-collected-heap).

The condition of `WEAVEC_OWNED_IF` is `return` or `!return`, or compares `return` with `0`, `NULL`, `false` or an enumerator that is zero. See [functions that can fail](/guides/safe-c/ownership/#functions-that-can-fail).

`weavec_leak(p)` is a function, not an annotation. It takes over the block that `p` owns and returns a plain pointer of the same type, for a block that [lives until the program ends](/guides/safe-c/ownership/#blocks-that-live-until-the-program-ends).

## C++ only

| Annotation                             | Where                     | Meaning                                                                                                                                                       |
| -------------------------------------- | ------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `class WEAVEC_ALIASED T`               | After `class` or `struct` | The same for a class: its objects are changed through pointers that others keep. See [Shared objects](/guides/safe-cxx/patterns/#shared-objects)              |
| `std::function<void()> WEAVEC_SENDS f` | Parameter, after its type | The function may run `f` on another thread, so callers can only capture what [may be sent](/guides/safe-cxx/threads/). Also on a struct that holds a callable |

## Tagged unions

Which member a union holds. See [Values of several types](/guides/safe-c/variants/).

| Annotation                    | Where                  | Meaning                                                        |
| ----------------------------- | ---------------------- | -------------------------------------------------------------- |
| `WEAVEC_TAGGED_BY(tag)`       | After the union's name | `tag`, a field of the same struct, says which member is stored |
| `WEAVEC_TAGGED_BY(tag, mask)` | The same               | The tag is `tag & mask`; `mask` is a constant or a macro       |
| `WEAVEC_WHEN(value, …)`       | After a member         | The member is stored when the tag has one of these values      |

An anonymous union or struct has its annotation after the closing brace: `struct { … } WEAVEC_WHEN(CALL);`.

## Foreign code

<!-- since 0.26.0 -->

Version %VERSION% has none of these.
<!-- /since -->

Contracts for libraries that WeaveC did not compile. See [Call other libraries](/guides/foreign-code/).

| Annotation                                         | Where                   | Meaning                                                                                                 |
| -------------------------------------------------- | ----------------------- | ------------------------------------------------------------------------------------------------------- |
| `WEAVEC_FOREIGN`                                   | Before a declaration    | The declaration is a contract: it says what the function does with its pointers, or what a global holds |
| `WEAVEC_COUNTED_BY(*n)`                            | Parameter of a contract | The count is read through the pointer `n` when the call is made                                         |
| `WEAVEC_FOREIGN_FIELD(type, member, annotations);` | At file scope           | Annotates a member of a struct that you cannot edit                                                     |

## How they expand

`WEAVEC_SAFE`, `WEAVEC_GUARDED` and `WEAVEC_UNSAFE` are Clang `annotate` attributes. Those on pointers are `[[clang::annotate_type(…)]]`, which works in every version of C, though Clang's `-pedantic` warns about the brackets before C23.

An annotation where it does not belong is an error in safe code, [bad-annotation](/reference/rules/bad-annotation/).
