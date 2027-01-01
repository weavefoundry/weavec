/*===- weavec.h - WeaveC source annotations for C ----------------*- C -*-===*\
|*
|* Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
|* See LICENSE for license information.
|* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
|*
|*===----------------------------------------------------------------------===*|
|*
|* weavec-cc guards every memory access of the C it compiles. WEAVEC_UNSAFE
|* marks the code that must not be guarded: a function (placed before its
|* definition) or a block (placed before a compound statement) whose accesses
|* read past an object on purpose (a word-at-a-time scan, a conservative
|* stack scan). The macro expands to nothing on compilers that do not
|* understand Clang's `annotate` attribute, so the code stays buildable with
|* any C toolchain.
|*
|*   #include <weavec.h>
|*
|*   WEAVEC_UNSAFE void scan(void) { ... }   // the body is an unsafe region
|*   WEAVEC_UNSAFE { ... }                   // or just a block
|*
|* A function marked no_sanitize("address") is an unsafe region too, as it is
|* to AddressSanitizer.
|*
\*===----------------------------------------------------------------------===*/

#ifndef WEAVEC_H
#define WEAVEC_H

#define WEAVEC_H_VERSION_MAJOR 3
#define WEAVEC_H_VERSION_MINOR 7

#if defined(__has_attribute)
#if __has_attribute(annotate)
#define WEAVEC_ANNOTATE_(text) __attribute__((annotate(text)))
#endif
#endif

#if defined(__has_attribute)
#if __has_attribute(annotate)
#define WEAVEC_ANNOTATE_ARGS_(...) __attribute__((annotate(__VA_ARGS__)))
#endif
#endif

#ifndef WEAVEC_ANNOTATE_
#define WEAVEC_ANNOTATE_(text)
#endif
#ifndef WEAVEC_ANNOTATE_ARGS_
#define WEAVEC_ANNOTATE_ARGS_(...)
#endif

/* The spelling must match weavec::frontend::UnsafeAnnotation. */

/**
 * Makes a function body (when placed before its definition) or a block (when
 * placed before a compound statement) an unsafe region: weavec-cc does not
 * guard its memory accesses or check its array indexes at run time. Keep
 * regions small and document the invariant that makes the code sound.
 */
#define WEAVEC_UNSAFE WEAVEC_ANNOTATE_("weavec.unsafe")

/*===-- Safe C (RFC 0041) -------------------------------------------------===*
 *
 * A safe function is checked against Safe C's rules when it is compiled and
 * rejected with an error naming the rule and the fix when it breaks one
 * (`weavec explain <rule>` explains each); once accepted, its
 * accesses are checked against the bounds its pointers carry. The bounds of
 * struct fields are believed where pointers are loaded and checked where
 * they are stored (RFC 0042), and the owners a function holds are followed
 * through it: a use after a release, a second release and a leak are errors
 * (RFC 0043). The guide is docs/pages/guides/safe-c.md. The spellings below
 * must match weavec::frontend::SafeAnnotation and its neighbors
 * (include/weavec/Frontend/SafeCheck.h). Under a compiler other than Clang
 * they expand to nothing, so safe C is plain C.
 *
 *   WEAVEC_SAFE int sum(const int *WEAVEC_COUNTED_BY(n) v, size_t n);
 *   WEAVEC_SAFE size_t length(const char *WEAVEC_NULL_TERMINATED s);
 *   WEAVEC_SAFE void push(struct list *l, struct node *WEAVEC_ESCAPES n);
 *   WEAVEC_SAFE char *find(char *s WEAVEC_LIFETIMEBOUND, char c);
 *   WEAVEC_SAFE struct node *WEAVEC_OWNED node_new(int v);
 *   WEAVEC_SAFE void node_free(struct node *WEAVEC_OWNED n);
 */

/** Makes a function definition safe (RFC 0041 §1, RFC 0043 §1). On a
 * declaration, says that a safe unit defines the function, whose safe
 * callers then call its body (RFC 0042 §6); the link fails if not.
 *
 * In C++ (RFC 0044 §1) it makes a function safe, or, after `struct` or
 * `class`, every member function the class defines: checked against Safe
 * C++'s rules when it compiles, and compiled as a guarded function. Of the
 * annotations below, safe C++ uses WEAVEC_ESCAPES (the callee keeps the
 * pointer, or a copy of the callable), WEAVEC_BORROWED (a pointer member
 * that is a borrow, which makes its class a view) and
 * WEAVEC_LIFETIMEBOUND, WEAVEC_SENDS (RFC 0046 §8), and, since RFC 0047,
 * the bounds (a pointer with a count is a std::span or a pointer declared
 * with one) and WEAVEC_ALIASED; an owner is a std::unique_ptr or a
 * container. The guides are docs/pages/guides/safe-cxx.md and
 * convert-cxx.md. */
#define WEAVEC_SAFE WEAVEC_ANNOTATE_("weavec.safe")
/** In a unit compiled with -fweavec-safe: keeps a function guarded (in C++,
 * a class's member functions too). */
#define WEAVEC_GUARDED WEAVEC_ANNOTATE_("weavec.guarded")
/** RFC 0047 §6. Once, after this header's #include, at the top of a source
 * or header file: every function whose definition starts in the file after
 * it is safe, with the member functions of the classes defined there,
 * whoever includes the file. It does not reach the files the file includes.
 * WEAVEC_GUARDED and WEAVEC_UNSAFE keep their meaning inside it. The
 * pragma's spelling must match SafeFilePragmaNamespace and
 * SafeFilePragmaWord. */
#if defined(__WEAVEC__)
#define WEAVEC_SAFE_FILE _Pragma("weavec safe")
#else
#define WEAVEC_SAFE_FILE
#endif

/* A build that must not see `[[…]]` before C23 (-std=c99 -pedantic-errors)
 * defines WEAVEC_TYPE_ANNOTATE_(...) as nothing before including this. */
#if defined(__clang__)
#ifndef WEAVEC_TYPE_ANNOTATE_
#define WEAVEC_TYPE_ANNOTATE_(...) [[clang::annotate_type(__VA_ARGS__)]]
#endif
/* (The spelling that C++ takes after a member function's parameters too.) */
#if defined(__cplusplus) && __cplusplus >= 201103L
#define WEAVEC_LIFETIMEBOUND [[clang::lifetimebound]]
#else
#define WEAVEC_LIFETIMEBOUND __attribute__((lifetimebound))
#endif
#else
#ifndef WEAVEC_TYPE_ANNOTATE_
#define WEAVEC_TYPE_ANNOTATE_(...)
#endif
#define WEAVEC_LIFETIMEBOUND
#endif

/**
 * After the `*` of a pointer type: the pointer points to `n` elements, `n`
 * being another parameter (or field) by name, or an integer constant.
 */
#define WEAVEC_COUNTED_BY(n) WEAVEC_TYPE_ANNOTATE_("weavec.counted_by", #n)
/** As WEAVEC_COUNTED_BY, or null whatever `n` is. */
#define WEAVEC_COUNTED_BY_OR_NULL(n)                                           \
  WEAVEC_TYPE_ANNOTATE_("weavec.counted_by_or_null", #n)
/** The pointer points to `n` bytes. */
#define WEAVEC_SIZED_BY(n) WEAVEC_TYPE_ANNOTATE_("weavec.sized_by", #n)
/** As WEAVEC_SIZED_BY, or null whatever `n` is. */
#define WEAVEC_SIZED_BY_OR_NULL(n)                                             \
  WEAVEC_TYPE_ANNOTATE_("weavec.sized_by_or_null", #n)
/** The pointer points to the elements before `e`, another parameter. */
#define WEAVEC_ENDED_BY(e) WEAVEC_TYPE_ANNOTATE_("weavec.ended_by", #e)
/** The pointer points to a string: its bytes up to and with its NUL. */
#define WEAVEC_NULL_TERMINATED WEAVEC_TYPE_ANNOTATE_("weavec.null_terminated")
/** As WEAVEC_NULL_TERMINATED, or null. */
#define WEAVEC_NULL_TERMINATED_OR_NULL                                         \
  WEAVEC_TYPE_ANNOTATE_("weavec.null_terminated_or_null")
/**
 * After the `*` of a parameter's type: the function may keep the pointer
 * after it returns, so the argument must not point into a stack. In C++
 * also after the `&` of a reference parameter, and after a member
 * function's parameter list for `this` (RFC 0048): a caller's local whose
 * address it is given lives in typed memory for its scope.
 *
 * With WEAVEC_OWNED, in C (`void append(struct node *parent, struct node
 * *WEAVEC_OWNED WEAVEC_ESCAPES n)`): the function takes the block, and
 * always leaves it below another argument, or in the block that it returns
 * unless that is null, so that the caller may go on using it until something
 * changes that one.
 */
#define WEAVEC_ESCAPES WEAVEC_TYPE_ANNOTATE_("weavec.escapes")
/**
 * RFC 0069. After the `*` of a parameter: the function keeps the pointer in a
 * WEAVEC_BORROWED member of what the parameter `p` points to, and nowhere
 * else (`void lexer_init(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx)
 * text)`). A caller may give what it only borrows, and uses its struct while
 * that is there. One that is kept by several names each: WEAVEC_KEPT_BY(key)
 * WEAVEC_KEPT_BY(value). Before the name of a struct given by value, it says so
 * of what the struct's WEAVEC_BORROWED members point to.
 */
#define WEAVEC_KEPT_BY(p) WEAVEC_TYPE_ANNOTATE_("weavec.kept_by", #p)
/**
 * After the `*` of a field's type: the field may hold a borrowed pointer
 * (a safe function's parameter) when its struct is a local variable; a
 * pointer loaded from it is borrowed.
 *
 * On a parameter that is a struct with owners, passed by value (RFC 0064 §4,
 * `void show(struct value WEAVEC_BORROWED v)`): the caller keeps them.
 *
 * In C++, on a view passed by value or on a reference (RFC 0053, amendments
 * 108 and 145, `std::string_view intern(std::string_view WEAVEC_BORROWED
 * text)`): the function keeps nothing of what it views or names, in what it
 * returns either; on a reference or a pointer to an
 * object of a WEAVEC_ALIASED class, it does not keep its address; and after a
 * member function's parameter list (amendment 116, `std::unique_ptr<Node>
 * clone() const WEAVEC_BORROWED`), it keeps nothing of its object, neither the
 * address nor a view of a part, and a value that it returns is at most a borrow
 * of what the object refers to (amendment 268, `Token next() WEAVEC_BORROWED`).
 */
#define WEAVEC_BORROWED WEAVEC_TYPE_ANNOTATE_("weavec.borrowed")
/**
 * After the `*` of a pointer type (a field, a parameter, a result, a local,
 * a global, an array's element): the pointer is the one responsible for
 * releasing its block (RFC 0043). A pointer field without it is a
 * reference, which safe code may keep but not release through.
 */
#define WEAVEC_OWNED WEAVEC_TYPE_ANNOTATE_("weavec.owned")
/**
 * RFC 0063. On a parameter in place of WEAVEC_OWNED: the function takes the
 * block if the condition over its result holds, and leaves it to the caller
 * if not. On what a parameter points to: the function leaves a block there
 * if it holds, and nothing if not.
 *
 *   int list_add(struct list *l, struct item *WEAVEC_OWNED_IF(return == 0) i);
 *   int read_file(const char *path, char *WEAVEC_OWNED_IF(return == 0) *out);
 *
 * On a struct that a parameter points to: the function leaves what it owns in
 * the struct if the condition holds, and nothing if not.
 *
 *   int parser_init(struct parser WEAVEC_OWNED_IF(return != 0) *p);
 *
 * With WEAVEC_DROPS after the `*`, a destructor that may refuse: it releases
 * what the struct owns, but not if the condition holds.
 *
 *   int stream_end(struct stream WEAVEC_OWNED_IF(return != 0) *WEAVEC_DROPS s);
 *
 * On a struct that is passed by value: the function takes what it owns if the
 * condition holds, and leaves that to the caller if not.
 *
 *   bool items_push(struct items *v, struct item WEAVEC_OWNED_IF(return) i);
 *
 * The condition is `return`, `!return`, or `return` compared with 0, NULL,
 * true, false or an enumerator that is zero. The body is checked against it,
 * and each caller tests the result.
 */
#define WEAVEC_OWNED_IF(condition)                                             \
  WEAVEC_TYPE_ANNOTATE_("weavec.owned", #condition)
/**
 * After the `*` of a parameter: the function releases every owner below
 * what the parameter points to and leaves them null (a destructor of a struct
 * the caller keeps, `void vec_free(struct vec *WEAVEC_DROPS v)`). After any
 * other call given such a pointer, its owners may hold blocks. On a pointer to
 * an owner, `struct num *WEAVEC_OWNED *WEAVEC_DROPS n`, what `*n` owns.
 */
#define WEAVEC_DROPS WEAVEC_TYPE_ANNOTATE_("weavec.drops")
/**
 * RFC 0066. After the `*` of a parameter: the function leaves the blocks that
 * what the parameter points to owns where a caller may go on using them. It
 * releases none of them but tables of pointers, which it may move to a larger
 * one (`struct node *node_new(struct arena *WEAVEC_PRESERVES a)`).
 */
#define WEAVEC_PRESERVES WEAVEC_TYPE_ANNOTATE_("weavec.preserves")
/**
 * RFC 0067. After the `*` of a parameter that points to a struct with a lock:
 * the caller holds the lock when it calls the function, and still does when
 * the function returns
 * (`struct job *WEAVEC_OWNED take(struct queue *WEAVEC_LOCKED q)`).
 */
#define WEAVEC_LOCKED WEAVEC_TYPE_ANNOTATE_("weavec.locked")
/**
 * RFC 0067. After the `*` of a parameter: no other thread has what it points
 * to while the function runs, which needs no lock for it. A function that
 * makes or destroys the lock of its parameter says so
 * (`void queue_init(struct queue *WEAVEC_UNSHARED q)`).
 */
#define WEAVEC_UNSHARED WEAVEC_TYPE_ANNOTATE_("weavec.unshared")
/**
 * RFC 0064. On an integer member of a struct (`int WEAVEC_REFCOUNT refs;`): it
 * counts the struct's owners. Each WEAVEC_OWNED pointer to such a struct is a
 * share of the block: `p->refs++` counts one more, which the next owner that is
 * given `p` takes, and `--p->refs` gives up the one that `p` is, which owns the
 * whole block if the count is zero then.
 */
#define WEAVEC_REFCOUNT WEAVEC_ANNOTATE_("weavec.refcount")
/**
 * RFC 0064 §3. After the `*` of a parameter's type: the function counts one
 * more share of the block, which its caller has when it returns
 * (`void obj_incref(struct obj *WEAVEC_SHARES o)`).
 */
#define WEAVEC_SHARES WEAVEC_TYPE_ANNOTATE_("weavec.shares")
/**
 * C++ only (RFC 0046 §8). After the type of a parameter that is a
 * type-erased callable (`std::function<void()> WEAVEC_SENDS task`), or a
 * struct or a container that holds one: the
 * function may keep the callable and run it on another thread, so a safe
 * caller passes one that captures by value only what may be sent.
 */
#define WEAVEC_SENDS WEAVEC_TYPE_ANNOTATE_("weavec.sends")
/**
 * RFC 0047 §5. After `class` or `struct` in a definition
 * (`class WEAVEC_ALIASED Env { ... };`): objects of the class, and of the
 * classes derived from it, are changed through pointers other objects keep
 * and through std::shared_ptr. A pointer or a reference to one is kept and
 * passed as those are (RFC 0068): a call does not end it, and after the object
 * was released it reads zeros. A borrow of what an object owns ends at a change
 * of another that may be the same; one that a call reaches through a pointer
 * of its own is not followed: the checked build finds it. Such a class owns no
 * std::variant, std::any or std::function, and is held in none.
 *
 * In C (RFC 0068, amendment 1) it says so of a struct, and of those that have
 * one as a member: `struct WEAVEC_ALIASED obj { ... };` for what the objects of
 * a collected heap begin with, which one list owns and all else refers to.
 */
#define WEAVEC_ALIASED WEAVEC_ANNOTATE_("weavec.aliased")

/*===-- One of several types (RFC 0054) -----------------------------------===*
 *
 * A union in a struct says which of the struct's fields tells which member
 * is live, and each member which values of that field it is for. A safe
 * function then reads and writes a member only after a comparison of the
 * field, which the compiler adds (`union-member` when it fails); a store of
 * a different value to the field clears the union; and the address of a
 * member is not taken. The struct's layout is unchanged.
 *
 *   struct value {
 *     enum kind kind;
 *     union {
 *       double number WEAVEC_WHEN(KIND_NUMBER);
 *       char *WEAVEC_OWNED text WEAVEC_WHEN(KIND_TEXT);
 *     } as WEAVEC_TAGGED_BY(kind);
 *   };
 *
 * The spellings must match TaggedByAnnotation and WhenAnnotation
 * (include/weavec/Frontend/SafeCheck.h).
 */

/** After a field of union type (or the closing brace of an anonymous
 * union): `tag`, a field of integer or enumeration type of the same struct,
 * says which member is live; `WEAVEC_TAGGED_BY(tag, mask)` compares the tag
 * after `& mask`, a constant. Several unions of a struct may have one tag. */
#define WEAVEC_TAGGED_BY(...)                                                  \
  WEAVEC_ANNOTATE_ARGS_("weavec.tagged_by", #__VA_ARGS__,                      \
                        WEAVEC_TAG_MASK_(__VA_ARGS__, -1, 0))
#define WEAVEC_TAG_MASK_(tag, mask, ...) (mask)
/** After a member of a tagged union: the constant values of the tag the
 * member is for. A member without one is never used by safe code. */
#define WEAVEC_WHEN(...) WEAVEC_ANNOTATE_ARGS_("weavec.when", __VA_ARGS__)

/**
 * Before the declaration of a function WeaveC does not compile (a library
 * the program links): the declaration is the function's contract, what it
 * does with what it is given, said with the annotations above. A safe
 * function may call a function no code WeaveC compiled defines only with
 * a contract (or a row of the library table), and every caller's
 * arguments are checked against it. In a contract a count may also be
 * `*p`, the integer a pointer parameter `p` points to when the call is
 * made (`WEAVEC_SIZED_BY(*destLen)`). Before the declaration of a global
 * such code defines, it says the same of the global's type.
 *
 *   WEAVEC_FOREIGN int compress(
 *       unsigned char *WEAVEC_SIZED_BY(*destLen) dest, unsigned long *destLen,
 *       const unsigned char *WEAVEC_SIZED_BY(sourceLen) source,
 *       unsigned long sourceLen);
 */
#define WEAVEC_FOREIGN WEAVEC_ANNOTATE_("weavec.foreign")

/**
 * At file scope, as a declaration of its own: the contract of a pointer
 * member of a struct a foreign header defines, which the program cannot
 * annotate where it is declared. The annotations are a member's (a bound
 * that names another member, WEAVEC_OWNED, WEAVEC_BORROWED):
 *
 *   WEAVEC_FOREIGN_FIELD(struct iovec, iov_base, WEAVEC_SIZED_BY(iov_len));
 */
#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(annotate)
/* Two declarations, since C++ takes no attribute after `__typeof__(...)`:
 * the member's type under a name, then that name with the annotations. */
#define WEAVEC_FOREIGN_FIELD_2_(type, field, n, ...)                           \
  typedef __typeof__(((type *)0)->field) weavec_foreign_member_##n##_;         \
  typedef weavec_foreign_member_##n##_ __VA_ARGS__                             \
      weavec_foreign_field_##n##_ WEAVEC_ANNOTATE_ARGS_(                       \
          "weavec.foreign_field", #type, #field)
#define WEAVEC_FOREIGN_FIELD_1_(type, field, n, ...)                           \
  WEAVEC_FOREIGN_FIELD_2_(type, field, n, __VA_ARGS__)
#define WEAVEC_FOREIGN_FIELD(type, field, ...)                                 \
  WEAVEC_FOREIGN_FIELD_1_(type, field, __COUNTER__, __VA_ARGS__)
#endif
#endif
#ifndef WEAVEC_FOREIGN_FIELD
#define WEAVEC_FOREIGN_FIELD(type, field, ...)                                 \
  typedef int weavec_foreign_field_unused_
#endif

/**
 * RFC 0043 amendment 71: `scheme = weavec_leak(copy);`: the block that `copy`
 * owns lives until the program ends. The result is a plain pointer to it, of
 * the same type, that any place may hold, and nothing releases.
 */
#if !defined(__cplusplus) && defined(__GNUC__)
#if defined(__WEAVEC__) && defined(__SANITIZE_ADDRESS__)
/* (RFC 0065: a program that looks for leaks finds none here.) */
extern void __lsan_ignore_object(const void *__p);
#define WEAVEC_STAYS_(block) __lsan_ignore_object(block)
#else
#define WEAVEC_STAYS_(block) ((void)0)
#endif
WEAVEC_GUARDED static __inline__ void *weavec_leak(void *WEAVEC_OWNED block) {
  WEAVEC_STAYS_(block);
  return block;
}
#define weavec_leak(block) ((__typeof__(block))weavec_leak(block))
#elif !defined(__cplusplus)
#define weavec_leak(block) (block)
#endif

#endif /* WEAVEC_H */
