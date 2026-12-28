## Memory safety

This project is compiled by WeaveC (`weavec-cc`, `weavec-c++`), which rejects C and C++ that is not memory-safe, as Rust's compiler does. Code that compiles has no use after free, no access out of bounds, no undefined behavior and, in C++, no data race. An access whose bound is not known until the program runs is checked there, and stops the program with a report.

### The loop

1. Edit.
2. Run `weavec check`. It checks every file of the project in seconds and builds nothing. `weavec check <path>...` checks some files, and `--format=json` prints one JSON object for each error.
3. Fix the first errors first. Each names its rule and the line says what to write instead. `weavec fix` writes the fixes that `weavec check` counts as fixable. `weavec explain <rule>` (in C++ `weavec explain <rule> c++`) prints the rule with an example that is rejected and its rewrite.
4. When nothing is left, build and run the tests with the checked build. A report such as `weavec: heap-buffer-overflow at file.c:12:3` is a bug at that line. Set `WEAVEC_RT_LEAKS=1` for the tests: a program then reports the heap blocks it lost when it ends, by where they were allocated, and exits with status 23. The compiler does not see every leak (an element of an array that is freed without them, a cycle).

### What not to do

- Do not silence a rule. `WEAVEC_GUARDED` and `WEAVEC_UNSAFE` take code out of the rules, and `weavec check --deny-exempt` rejects both. If a function really cannot be safe (assembly, `setjmp`, a pointer made from an integer), keep it to a few lines, and say why in a comment and to the person you work for.
- Do not write around an error with a cast or a copy before you have read it. `stale-borrow`, `owner-moved` and `owner-leak` in code that used to work are usually real bugs: say so.
- If you are sure that an error is wrong, make the smallest change that satisfies it, and report the rejected code.

### Safe C++

Write modern C++ (C++20 or later) in which values own things and references are short:

- Own with values, containers and `std::unique_ptr`. No `new`, `delete`, `malloc` or pointer arithmetic. Take what you keep by value and `std::move` it into place.
- A reference, pointer, iterator, `std::string_view` or `std::span` ends when what it points into is changed, moved or destroyed. Finish with it first, or take it again, or keep an index or a key. Do not change a container in a range-based `for` over it.
- A function may return a reference or a view into an argument or into `*this`. It may not return one into a local.
- Do not keep a reference, `std::string_view` or `std::span` in an object that lives longer than one call: keep a `std::string`, a `std::vector`, an index or a `std::shared_ptr<const T>`. An object may keep views of its own private members only if its class deletes its copy operations and changes no member that a view points into (a `std::deque` or a map may grow; clear the views before what they point into). It may keep iterators of its own `std::list`, `std::map` or `std::set` and change them, and forgets one before it erases the element: the compiler does not check that, and a stale one reads a cleared element. If a function must keep the address of what a parameter refers to, its declaration says `WEAVEC_ESCAPES` (`#include <weavec.h>`). If a member function only reads a view it is given and its class holds views, its declaration says `std::string_view WEAVEC_BORROWED text`.
- For graphs, trees with cross links, and arenas, keep the nodes in one `std::vector` and refer to them by index.
- To keep a tree of `std::unique_ptr` whose nodes point back (`Node *parent`), as when you convert a program, write `class WEAVEC_ALIASED Node` on the base and on each class derived from it. Its functions may then keep the address of an object, and a `Node *` or `Node &` stays good across calls, a removal included. Copy what a node owns (`std::string name = node.name;`) before you change another node. One that keeps none says `WEAVEC_BORROWED` after its parameter list, or on the parameter. Set a back pointer again when you move its target, and clear it before you release the target.
- Through a `std::shared_ptr<T>` you may only read. What several owners change is a `std::shared_ptr<weavec::cell<T>>` (`#include <weavec/cell.h>`), which works as Rust's `Rc<RefCell<T>>`: `list->write()->push_back(x)`, and `const auto items = list->read();` before a loop over `*items`.
- One of several types is a `std::variant` with `std::visit` or `std::get_if`, or a class hierarchy. Not a `union`, and not `reinterpret_cast`.
- A callable used during a call may capture by reference (take it as a template parameter or `const std::function<…> &`), and so may one that a local variable or a local container holds. One that is kept longer captures by value. It may capture `this` if it is kept in a member of the same object and the class deletes its copy operations.
- Between threads, pass values. What two threads share is `const`, atomic, or a class that owns its `std::mutex` and locks it in every member function. A `std::jthread` or a `std::thread` that is joined in the same function may borrow a local.
- In a class that owns its mutex, put what the lock guards into one `struct State`, and write private helpers as functions of `State &`: the public function locks once and passes `state_`. Never lock again in a helper. A thread that is a member is the last member, and starts in the constructor.
- A file is a `std::ifstream`, or a `std::unique_ptr<std::FILE, Close>` with a deleter of yours. `std::fclose(file.release())` closes it and says whether all of it was written.
- To read or write bytes, use `std::memcpy` or `std::bit_cast` on integers and floating-point values.

### Safe C

Write C11 or later, `#include <weavec.h>`, and declare what the compiler cannot see. Each annotation goes after the `*`. Write it once, on the first declaration (the one in the header): the definition may leave it out.

- `WEAVEC_COUNTED_BY(n)`: the pointer reaches `n` elements, where `n` is another parameter, a field beside it, or a constant. `WEAVEC_SIZED_BY(n)` counts bytes. For a vector, `n` is its capacity, not its length: `items[len++] = x` is outside of `WEAVEC_COUNTED_BY(len)`.
- `WEAVEC_NULL_TERMINATED`: a string, for reading. A buffer you write is not one: give it its size, or no annotation. A parameter that may be null is `WEAVEC_NULL_TERMINATED_OR_NULL`.
- `WEAVEC_OWNED`: whoever has the pointer must release it once. Put it on a field, a result or a parameter that takes the block. `malloc` returns an owner and `free` takes one, and so does a function you write that says `WEAVEC_OWNED`.
- `WEAVEC_OWNED_IF(return == 0)`, on a parameter: the function takes the block only with these results, and the caller keeps it with the others: `int list_add(struct list *l, struct item *WEAVEC_OWNED_IF(return == 0) it)`. On what a parameter points to, `int read_all(FILE *f, char *WEAVEC_OWNED_IF(return == 0) *out)`, it says when there is a block in `*out`. On a struct that the function fills in, `int parser_init(struct parser WEAVEC_OWNED_IF(return != 0) *p)`, it says when there is anything to release in it. The condition compares `return` with zero, or is `return` or `!return`. The caller tests the result.
- `WEAVEC_DROPS`: the function releases what the struct it is given owns, and leaves it empty. Put it on the parameter of a destructor of a struct that is not itself on the heap: `void words_free(struct words *WEAVEC_DROPS list)`.
- `WEAVEC_ESCAPES`: the function keeps the pointer it is given, for longer than the call.
- `WEAVEC_KEPT_BY(s)`: the function keeps the pointer in a `WEAVEC_BORROWED` field of what the parameter `s` points to, as one that starts a lexer does: `void lexer_init(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) source)`. Prefer it to `WEAVEC_ESCAPES`, which every caller up to `main` would have to say too. The type of a function pointer says these as its functions do.
- `WEAVEC_BORROWED`, on a field: the struct is a view (a slice, a parser's context) that lives no longer than what the field points into. Use it in a local or pass it on; do not store it.
- `WEAVEC_LIFETIMEBOUND`, after a parameter's name: the result points into what the parameter points to, as in `struct entry *map_find(struct map *m WEAVEC_LIFETIMEBOUND, …)`. With a `WEAVEC_OWNED` result, the new block holds the pointer in a `WEAVEC_BORROWED` field: `struct lexer *WEAVEC_OWNED lexer_new(const char *source WEAVEC_LIFETIMEBOUND)`. Free that block before what it refers to.
- `WEAVEC_LOCKED`, on a parameter: the caller holds the lock of the struct. `WEAVEC_UNSHARED`: no other thread has the struct, as in the function that calls `pthread_mutex_init` on it.
- `WEAVEC_PRESERVES`, on a parameter: the function may add to what the parameter's struct owns, and releases none of it, so that its callers keep their pointers into it: `struct node *node_new(struct tree *WEAVEC_PRESERVES t WEAVEC_LIFETIMEBOUND, int op)`. A function in the same file needs none.
- `WEAVEC_REFCOUNT`, on an integer member: it counts the struct's owners. Each `WEAVEC_OWNED` pointer to the struct is then one share: `o->refs++` counts one, which the next owner that is given `o` takes, and `if (--o->refs == 0) free(o);` gives one up. `WEAVEC_SHARES`, on a parameter, is for a function that only counts: `void obj_incref(struct obj *WEAVEC_SHARES o)`.
- `WEAVEC_BORROWED`, on a parameter that is a struct with owners, passed by value: the function only looks at it, and the caller keeps it: `void show(struct value WEAVEC_BORROWED v)`. Without it, the call moves the owners.
- `WEAVEC_TAGGED_BY(kind)` on a union in a struct, and `WEAVEC_WHEN(KIND_A)` on its members: read a member only under a test of the tag, and set the tag before the member.

When you convert a file that is not annotated yet, run `weavec fix <file>` first. It writes the owners, and the errors that stay are the ones to think about.

Shapes that the rules accept:

- **Append to a list.** Own the head and the links, and keep the tail a plain pointer that is moved after the store: `end->next = node_new(); end = end->next;`. `if (q->tail) q->tail->next = n; else q->head = n; q->tail = n;` is accepted as it is. A tail that is the address of the last link works too: `struct job *WEAVEC_OWNED *tail;`, `*q->tail = job; q->tail = &job->next;`.
- **Prepend a node.** `static void push(struct list *l, struct node *WEAVEC_OWNED n) { n->next = l->head; l->head = n; }`. After `push(l, n)` in the same file, `n` still points to the node, as a borrow.
- **Take a node out of a list.** Write it as plain C: `n = l->head; l->head = n->next; free(n);`, or `if (prev) prev->next = cur->next; else l->head = cur->next; free(cur);`. The local owns the block once the place that held it is assigned, so assign that place before you free the node.
- **Start a thread.** Name its function in the call: `pthread_create(&t, NULL, worker, &work)`. What it is given is a struct with a mutex, a local that is not used until `pthread_join`, or a block that a `void *WEAVEC_OWNED` parameter takes. Put a mutex into the struct whose members it guards, hold it wherever you use one, and copy out what you need after the unlock. A thread leaves its result in the struct. To split an array among threads, give each a struct with its part and a `WEAVEC_COUNTED_BY` count, and work on this thread's part by calling the same function.
- **Free a list.** Read the next node before the node goes, and clear the head at the end: `n = l->head; while (n) { struct node *next = n->next; free(n); n = next; } l->head = NULL;`.
- **Many objects that live and die together** (a syntax tree, a symbol table, a graph with cycles). Use the arena in `<weavec/arena.h>`: `struct weavec_arena a = {0};`, then `struct node *n = weavec_arena_new(&a, struct node);`, `weavec_arena_array(&a, int, n)`, `weavec_arena_strdup(&a, text)`, and one `weavec_arena_free(&a);`. The links are plain pointers. Everything is zero at first, and no result is null.
- **A heap that collects garbage** (an interpreter's objects, which refer to each other in any way). One list owns every object, and every other pointer to one only refers. Say so on the struct that they all begin with: `struct WEAVEC_ALIASED obj { int kind; bool marked; struct obj *WEAVEC_OWNED next; };`. Then a plain `struct obj *` stays good across the calls that may collect, and one to an object that was freed too early reads zeros, or stops the checked build.
- **A list whose nodes move (an LRU cache, a doubly linked list).** `next` and `head` own, `prev` and `tail` are plain. Take a node out as plain C does: `if (n->prev) n->prev->next = n->next; else l->head = n->next;`, then `if (n->next) n->next->prev = n->prev; else l->tail = n->prev;`. After that `n` owns its block, also while you walk the list with `next = n->next;` read first: free it, store it, or return it from a `struct node *WEAVEC_OWNED detach(struct list *l, struct node *n)`, with `n->next = n->prev = NULL;` first. A `static void detach(l, n)` may also leave it: its caller then owns `n`. The program stops if `n` was not in that list. The last node leaves with `n = l->tail; l->tail = n->prev; if (l->tail) l->tail->next = NULL; else l->head = NULL;`.
- **The lists of `<sys/queue.h>`.** Include `<weavec/queue.h>` in its place: `SLIST`, `STAILQ`, `SIMPLEQ`, `LIST` and `TAILQ` with the same macros, and lists that own their nodes. After `TAILQ_REMOVE(&q, n, link)`, `n` owns its block: free it, or insert it elsewhere. `TAILQ_FOREACH_SAFE` may remove the node it is at.
- **A container for several types.** A macro that declares the struct and its functions works, with the function that releases an element as an argument. Name an owning element type with a typedef, `typedef char *WEAVEC_OWNED text;`, and write `DECLARE_STACK(texts, text, free)`.
- **A block that is never freed.** For a setting or a table that lives until the program ends, declare the global `WEAVEC_OWNED`. If the same place may also hold a string literal, store `weavec_leak(copy)`, a plain pointer that nothing releases.
- **Files.** What `fopen` returns is owned as a block is, and `fclose` releases it, on every path. `FILE *in = path ? fopen(path, "r") : stdin;`, and `if (in != stdin) fclose(in);` at the end, is accepted. A struct that keeps a file says `FILE *WEAVEC_OWNED out`. So with `popen`, `opendir` and `getaddrinfo`, each with the function that releases it.
- **Replace what a field owns.** Free the old block, or move it out, before you store the new one.
- **Return a second value.** An `int *` or a `struct result *` out parameter is fine. So is a new block: `int read_name(FILE *f, char *WEAVEC_OWNED_IF(return == 0) *out)`, which returns `-1` before it stores into `*out` or `0` after. An owner in a struct can be passed the same way: `push(&l->head, n)` for `void push(struct node *WEAVEC_OWNED *head, struct node *WEAVEC_OWNED n)`. For a pointer with a count, pass the struct.
- **Take a block, or fail.** `if (list_add(l, it) != 0) { item_free(it); return -1; }` needs `WEAVEC_OWNED_IF(return == 0)` on `list_add`'s parameter, unless `list_add` is `static` in this file.
- **Only look at something.** Take `const struct entry *`. A function (or a function pointer in a table) that takes it without `const` may change it, and ends the borrows into it, unless it says `WEAVEC_PRESERVES`.
- **Stop the program.** Mark a function that never returns `_Noreturn`, or the compiler thinks that the code after it runs.
- **Take a format.** Say `__attribute__((format(printf, 1, 2)))`, and its callers' arguments are checked.

Change a counted pointer and its count in adjacent statements. After `free(s->data)`, assign `s->data` before you return. Arithmetic on integers wraps, shifts are defined, and a division by zero stops the program.

### Code from elsewhere

The C and C++ standard libraries and POSIX are known. Another library, which WeaveC did not compile, is called through a declaration that says what it does with the pointers it gets: `weavec explain foreign-call` shows how to write one. Compiling the library's source with WeaveC needs no declaration.
