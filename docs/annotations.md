# The weavec.h header

`weavec.h` declares `WEAVEC_UNSAFE` and the annotations of
[safe functions](pages/guides/safe-c.md) ([RFC 0041](rfcs/0041-safe-c.md),
[RFC 0042](rfcs/0042-typed-memory.md), [RFC 0043](rfcs/0043-ownership.md);
in C++, [RFC 0044](rfcs/0044-safe-cxx.md) and
[its guide](pages/guides/safe-cxx.md)).
`weavec-cc` puts the header on the system include path
(`#include <weavec.h>`) and defines `__WEAVEC__` to `1` in every unit it
compiles with WeaveC enabled. The header is at version 3.6
(`WEAVEC_H_VERSION_MAJOR`, `WEAVEC_H_VERSION_MINOR`): 3.0 added
`WEAVEC_OWNED` and made `WEAVEC_SAFE` name the one safe tier
([RFC 0043](rfcs/0043-ownership.md)), below; 3.1 adds no macro and gives
the existing ones their meaning in C++ ([RFC 0044](rfcs/0044-safe-cxx.md),
_In C++_ below); 3.2 adds `WEAVEC_SENDS` ([RFC 0046](rfcs/0046-thread-safety.md));
3.3 adds `WEAVEC_SAFE_FILE` and `WEAVEC_ALIASED` and gives the bounds their
meaning in C++ ([RFC 0047](rfcs/0047-conversion-in-place.md)); 3.4 adds no
macro and lets `WEAVEC_ESCAPES` follow a reference's `&` and a member
function's parameter list ([RFC 0048](rfcs/0048-safe-code-without-the-shadow.md));
3.5 adds `WEAVEC_TAGGED_BY` and `WEAVEC_WHEN`, a union's tag
([RFC 0054](rfcs/0054-one-of-several-types.md)); 3.6 adds `WEAVEC_FOREIGN`
and `WEAVEC_FOREIGN_FIELD`, the contracts of code WeaveC did not compile,
and `*p` as a count in one
([RFC 0057](rfcs/0057-foreign-code-by-contract.md), _Contracts_ below).

`WEAVEC_UNSAFE` expands to `__attribute__((annotate("weavec.unsafe")))`
under compilers that understand Clang's `annotate` attribute and to nothing
under the others, so code that uses it stays buildable with any C
toolchain. Copy the header into a project that must also build without
WeaveC installed.

| Form                                         | Placement                      | Meaning                                    |
| -------------------------------------------- | ------------------------------ | ------------------------------------------ |
| `WEAVEC_UNSAFE void f(…) { … }`              | before a function definition   | The function's body is an _unsafe region_. |
| `WEAVEC_UNSAFE { … }`                        | before a compound statement    | The block is an unsafe region.             |
| `struct S { WEAVEC_UNSAFE int f(…) { … } };` | before a member function (C++) | The member's body is an unsafe region.     |

In C++ ([RFC 0039](rfcs/0039-cxx.md) §8) a function in a namespace or a
class takes the annotation as a function does; a template defined inside an
unsafe region is unsafe in every instantiation, and a lambda's body inside
an unsafe block is in the block.

In an unsafe region `weavec-cc` does not guard memory accesses and does not
check array indexes ([RFC 0035](rfcs/0035-guard-by-default.md) §2.6,
amendment 8). A region is decided by source location: code inlined into it
from elsewhere keeps its guards, and the runtime's allocator still validates
every `free` made in it. The enforcement ledger records each access in a
region as `unguarded` with the reason `unsafe`.

```c
#include <stdint.h>
#include <weavec.h>

WEAVEC_UNSAFE void write_register(uintptr_t address, uint32_t value) {
  *(volatile uint32_t *)address = value;
}

unsigned long first_word(const char *s) {
  unsigned long word;
  WEAVEC_UNSAFE {
    word = *(const unsigned long *)s; /* may read past the string on purpose */
  }
  return word;
}
```

A function kept from AddressSanitizer (`__attribute__((no_sanitize("address")))`,
`no_sanitize_address` or `disable_sanitizer_instrumentation`) is an unsafe
region too, with no source change.

## Safe functions

| Form                                                       | Placement                                                                                                                                   | Meaning                                                                                                                                                                                                                                                                                                      |
| ---------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `WEAVEC_SAFE`                                              | before a function definition                                                                                                                | The function is safe: checked against Safe C's rules when it compiles, its accesses checked against its pointers' bounds.                                                                                                                                                                                    |
| `WEAVEC_SAFE`                                              | before a function declaration, in a unit with safe functions                                                                                | The function is defined safe: safe callers call its body, `<name>.weavec.safe`, and the link fails when no unit defines it safe. Elsewhere it is ignored on a declaration.                                                                                                                                   |
| `WEAVEC_SAFE_FILE`                                         | once, after `#include <weavec.h>`, at the top of a source or header file                                                                    | RFC 0047 §6: every function the file defines after it is safe, in every unit that includes the file, without `-fweavec-safe`; it does not reach the files the file includes. Expands to `_Pragma("weavec safe")` under WeaveC and to nothing elsewhere. |
| `WEAVEC_GUARDED`                                           | before a function definition                                                                                                                | In a unit compiled with `-fweavec-safe`, the function stays guarded.                                                                                                                                                                                                                                         |
| `T *WEAVEC_COUNTED_BY(n) p`                                | after a pointer type's `*`                                                                                                                  | `p` points to `n` elements; `n` is an integer parameter or field by name, or a constant.                                                                                                                                                                                                                     |
| `T *WEAVEC_COUNTED_BY_OR_NULL(n) p`                        | the same                                                                                                                                    | As above, or null.                                                                                                                                                                                                                                                                                           |
| `void *WEAVEC_SIZED_BY(n) p`, `WEAVEC_SIZED_BY_OR_NULL(n)` | the same                                                                                                                                    | `p` points to `n` bytes (or is null).                                                                                                                                                                                                                                                                        |
| `T *WEAVEC_ENDED_BY(e) p`                                  | the same                                                                                                                                    | `p` points to the elements before the pointer parameter `e`.                                                                                                                                                                                                                                                 |
| `char *WEAVEC_NULL_TERMINATED s`                           | the same                                                                                                                                    | `s` points to a string, up to and with its NUL.                                                                                                                                                                                                                                                              |
| `char *WEAVEC_NULL_TERMINATED_OR_NULL s`                   | the same                                                                                                                                    | As above, or null.                                                                                                                                                                                                                                                                                           |
| `T *WEAVEC_DROPS p`                                        | after a parameter's `*`                                                                                                                     | The function releases every owner below what `p` points to and leaves it null (a destructor of a struct the caller keeps); callers treat those owners as null after the call. Without it, owners below an argument a call may change may hold blocks after the call.                                         |
| `T *WEAVEC_OWNED p`                                        | after a pointer type's `*`: a field, a parameter, a result, a local, a global, an array's element, a function pointer's parameter or result | `p` is the one pointer responsible for releasing its block (an _owner_): a result gives the caller a block to release, a parameter takes the caller's block, a field must be released or moved out before its struct. A pointer field that is neither `WEAVEC_OWNED` nor `WEAVEC_BORROWED` is a _reference_. |
| `T *WEAVEC_ESCAPES p`                                      | after a parameter type's `*`                                                                                                                | The function may keep `p` (as a reference) after it returns; callers must not pass a stack address.                                                                                                                                                                                                          |
| `T *WEAVEC_BORROWED f`                                     | after a field type's `*`                                                                                                                    | The field may hold a borrowed pointer when its struct is a local variable; a pointer loaded from it is borrowed.                                                                                                                                                                                             |
| `T *p WEAVEC_LIFETIMEBOUND`                                | after a parameter's name                                                                                                                    | The function's result may point into `p` (Clang's `lifetimebound`).                                                                                                                                                                                                                                          |
| `union { … } u WEAVEC_TAGGED_BY(tag)`, `WEAVEC_TAGGED_BY(tag, mask)` | after a union field's name, or after an anonymous union's closing brace | RFC 0054 §3: `tag`, an integer or enumeration field of the same struct (at most 64 bits, the tag of no other union), says which member is live (`tag & mask` with a mask). A safe function uses a member after a comparison of the tag the compiler adds (`union-member` when it fails), a store of a new value to the tag clears the union, and no member's address is taken. Expands to `annotate("weavec.tagged_by", "<tag>[, <mask>]")`. |
| `T m WEAVEC_WHEN(value, …)`                                | after a member of a tagged union | The constant values of the tag the member is for. Every member that holds a pointer has one; a member without one is not used by safe code. Expands to `annotate("weavec.when", value, …)`. |

### Contracts

A safe function reaches code WeaveC did not compile only through a
contract ([RFC 0057](rfcs/0057-foreign-code-by-contract.md),
[the guide](pages/guides/foreign-code.md), the rule `foreign-call`). The C
library's are the rows of the library table. A program declares the rest:

| Form                                                                      | Placement                                  | Meaning                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |
| ------------------------------------------------------------------------- | ------------------------------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `WEAVEC_FOREIGN int f(char *WEAVEC_COUNTED_BY(n) p, size_t n);`           | before a function declaration with no body | The declaration is the contract of a function no code WeaveC compiled defines: what it does with what it is given, said with the annotations of this page. Through a pointer it uses at most what the bound gives (one object with no bound; nothing through a pointer to an incomplete type or `void`), it keeps only a `WEAVEC_ESCAPES` parameter, releases only a `WEAVEC_OWNED` one, and its result has the bound and the owner its declaration states and lives as long as a `WEAVEC_LIFETIMEBOUND` parameter. Safe code may then call it, and every call, from safe and from guarded code, is checked against it. The language checks the declaration against the library's prototype, before or after it. In a unit that defines the function the mark means nothing. `bad-annotation` on a definition, on a member function, and for a function the library table has a row for. Expands to `annotate("weavec.foreign")`. |
| `WEAVEC_FOREIGN extern char *WEAVEC_NULL_TERMINATED name;`                | before an `extern` variable declaration    | The same for a global foreign code defines: its type's annotations are believed.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| `WEAVEC_COUNTED_BY(*p)`, `WEAVEC_SIZED_BY(*p)` and their `_OR_NULL` forms | on a parameter of a contract               | The count is the integer the parameter `p` points to when the call is made (a capacity passed by reference, which the function overwrites with a length). A null `p` is a count of zero. Only in a contract, and not on a result.                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |
| `WEAVEC_FOREIGN_FIELD(type, member, annotations);`                        | at file scope                              | The pointer member `member` of the struct or union `type`, which a header the program does not own defines, has `annotations` (a bound that names another member, `WEAVEC_OWNED`, `WEAVEC_BORROWED`) as if its declaration carried them: it is a member of typed memory. `bad-annotation` for a member that is not a pointer, one with an annotation of its own, a second that differs, and a contract that gives foreign code a struct with a member `WEAVEC_ENDED_BY` bounds (typed memory keeps a count beside a member's pointer, and no end). Expands to two `typedef`s that are never used (the member's type under a name, then that name with the annotations and `annotate("weavec.foreign_field", "<type>", "<member>")`).                                                                                                                                                                                              |

Under a compiler that is not WeaveC, `WEAVEC_FOREIGN` expands to nothing
(the declaration is a plain redeclaration) and `WEAVEC_FOREIGN_FIELD` to an
unused `typedef`. `-fweavec-contracts=<header>` includes a header of
contracts in every unit of a build.

The bounds (`WEAVEC_COUNTED_BY`, `WEAVEC_SIZED_BY`, `WEAVEC_ENDED_BY`,
their `_OR_NULL` forms and `WEAVEC_NULL_TERMINATED`) are no longer needed
for a function to be safe ([RFC 0056](rfcs/0056-bounds-without-declarations.md)):
a pointer with none that a safe function indexes has its bound found when
the function runs, the extent of the object the runtime's records place it
in. A declared bound promises the length the program means, which can be
less than the object (an index past it stops where a found bound lets it
pass); it is compared with a count, with no lookup when the function runs;
a safe caller passes it to its callees; and readers and other compilers see
it. `weavec-cc --weavec-audit` lists the declarations whose bound is found,
and `weavec-cc --weavec-fix-bounds` writes the proposed ones.
`-fweavec-safe-bounds=declared` requires them, as before.

### In C++

`weavec-c++ -fweavec-safe` makes a unit's functions
[safe C++](pages/guides/safe-cxx.md). The header's macros mean:

| Form | Where | Meaning in C++ |
| --- | --- | --- |
| `WEAVEC_SAFE`, `WEAVEC_GUARDED` | before a function definition, or after `struct` or `class` | The function, or every member function the class defines, is safe (in a unit without the flag) or stays guarded (in a unit with it). |
| `WEAVEC_UNSAFE` | as in C | Unchanged: a function or a block without guards. A safe function holds no such block. |
| `T *WEAVEC_ESCAPES p`, `T &WEAVEC_ESCAPES r`, `F WEAVEC_ESCAPES f` | a parameter | The callee keeps the pointer or the address of what the reference names (as a reference), or a copy of the callable. A safe function that stores such an address needs it (RFC 0048 §4); a caller's local passed for it is placed in typed memory for its scope; a callable that captures by reference is not passed. |
| `void f() WEAVEC_ESCAPES;` | after a member function's parameter list | The function keeps `this` (RFC 0048 §4), which an object of a `WEAVEC_ALIASED` class is kept by without it. |
| `T *WEAVEC_COUNTED_BY(0) end()` | a result, parameter or member | A pointer to no element: an end, compared and subtracted, never read (RFC 0048 §2.2). |
| `std::function<void()> WEAVEC_SENDS task` | a parameter of a type-erased callable, after its type | RFC 0046 §8: the function may keep the callable and run it on another thread; a safe caller passes a callable that captures by value only what may be sent. The same on every declaration; `bad-annotation` on any other type, and in C. |
| `T *WEAVEC_BORROWED m` | a pointer member | The member is a borrow, not a reference: its class is a view, as a class with a reference member is. |
| `WEAVEC_LIFETIMEBOUND` | after a parameter's name | The result points into this argument (Clang's `lifetimebound`); without any, a view result points into every view passed by value, or, when there is none, into the reference arguments. |
| The bounds annotations | as in C, on parameters, results, data members and globals | RFC 0047 §1: the same as in C. A member's count names a sibling member; a member function's result may be counted by a member of its class. Every declaration of a function, and every override of a virtual one, gives the same bounds. |
| `class WEAVEC_ALIASED Env { … };` | after `class` or `struct` | RFC 0047 §5: objects of the class, and of the classes derived from it, are changed through pointers other objects keep and through `std::shared_ptr`. The class owns no `std::variant`, `std::any` or `std::function`; `bad-annotation` in C. |
| `WEAVEC_OWNED`, `WEAVEC_DROPS` | — | Safe C's. In a safe C++ function's own declaration they are an error (`bad-annotation`): an owner is a `std::unique_ptr` or a container. |

The `WEAVEC_SAFE` and `WEAVEC_GUARDED` forms expand to `annotate`
attributes as `WEAVEC_UNSAFE` does. The pointer annotations expand to
`[[clang::annotate_type("weavec.…", "n")]]` under Clang (in every C mode;
`-pedantic` warns that `[[…]]` is a C23 extension before C23) and to
nothing under other compilers. Clang's own `counted_by`, `sized_by`,
`counted_by_or_null` and `sized_by_or_null` on struct fields count as the
WeaveC forms. In a safe function the bounds of struct fields are used when
the program runs: a pointer loaded from a field is believed to have the bytes
its declaration gives, and a pointer stored there is checked against them.
The compiler adds implicit `annotate("weavec.field", …)` and
`annotate("weavec.count", …)` attributes to such fields for that; they are
not spellings a program writes.

`WEAVEC_OWNED` expands to `[[clang::annotate_type("weavec.owned")]]`
under Clang and to nothing under other compilers, so owned C is plain C;
its spelling lives in `weavec.h` and as `OwnedAnnotation` in
`include/weavec/Frontend/SafeCheck.h`. A local that receives the result of
a call that returns an owner (`malloc`, a function whose result is
`WEAVEC_OWNED`) is an owner without the annotation; a local that takes a
block out of a place says `WEAVEC_OWNED` to move it, and borrows without.

The ownership annotations of earlier versions (`WEAVEC_OWNED`,
`WEAVEC_BORROWED`, `WEAVEC_ASSUME` and the rest) were deleted with the
ownership analysis that read them
([RFC 0036](rfcs/0036-deterministic-heap-reuse.md)). `WEAVEC_COUNTED_BY`
returned with RFC 0041, `WEAVEC_BORROWED` with RFC 0041 and
`WEAVEC_OWNED` with RFC 0043, with the meanings above, which Safe C's
rules check ([the rules](../resources/safe/rules.md)). `annotate` payloads that do not
start with `weavec.` are ignored. The [unsafe boundaries
guide](pages/guides/unsafe.md) says when a region is the right tool.
