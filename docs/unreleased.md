<!-- Shown above the release notes until version 0.26.0 is out. Then replace
     the version here and the text below with what comes after it. -->

## On the main branch

These come with the next version. The pages they changed say so. To use them now, [build from source](/getting-started/installation/#build-from-source).

- **`weavec check` checks a project.** One command, [`weavec`](/reference/weavec/), checks every file of a project against the rules in seconds, without a build, and prints each cause once, as text or JSON. `weavec fix`, `weavec audit` and `weavec explain` take the place of `weavec-cc --weavec-fix`, `--weavec-audit` and `--weavec-explain`, and find the project themselves. `weavec new` starts one.
- **`weavec fix` writes who owns what.** It reads which pointers are freed, returned and stored, and writes `WEAVEC_OWNED` and `WEAVEC_DROPS`, so that [converting a C file](/guides/convert-c/) starts with one command.
- **Instructions for coding agents** come with the compiler: `weavec agents` [prints them](/guides/agents/), and `weavec check --deny-exempt` keeps an agent from switching the rules off.
- **Shared state in one thread.** [`weavec::cell<T>`](/guides/safe-cxx/patterns/), in `<weavec/cell.h>`, is a value that any of its owners may change, checked when the program runs. It is Rust's `RefCell`.
- **More correct code is accepted**, and less that is wrong. Safe C follows owners through structs, arrays of structs, tagged unions, and loops that free them. A block may be stored in a list and still used through the local that made it, a function may start the struct it is given, and a caller knows from the result it tests whether a call kept anything. `memmove` may close or open a gap in an array of owners. Popping, removing and inserting in a linked list, with `prev` and `cur` or through a pointer to the link, need no annotation on the locals. One local may hold an entry that was found or a new one. A function that prepends the node it is given needs no test, and its caller may go on using the node. See [ownership](/guides/safe-c/ownership/).
- **Safe C++ reads the member functions it can see.** A call of one ends the borrows of what its body changes, not of the whole object: two references from a class that makes its objects on first use live side by side. See [What ends a borrow](/guides/safe-cxx/borrows/#what-ends-a-borrow). A loop that keeps the longest name in a `std::string_view` is accepted, whatever constructors the elements have. A function may take a `std::unique_ptr` to a base class by value and return it, alone or in a tree.
- **An error says what to write for your code.** A callback that captures its event loop is told the parameter to take instead, an iterator given to a member function the key to pass, a change through a `std::shared_ptr` the [`weavec::cell`](/reference/rules/owner-path/#shared-by-one-thread), and a view kept beside its text what to keep in its place. `weavec fix` writes the cell for a local, and a copy where one is enough.
- **A signal handler that only sets a flag** may be registered by safe code. See [`signal-handler`](/reference/rules/signal-handler/).
- **A lexer may keep its token beside its place.** What a `WEAVEC_BORROWED` field holds may be stored in another field of the same struct. See [`escape`](/reference/rules/escape/).
- **A printf wrapper with no `format` attribute** is an error, and `weavec fix` writes the attribute.
- **An annotation in the wrong place** says where it goes: `WEAVEC_DROPS` after the `*`, `WEAVEC_LIFETIMEBOUND` after the name.
- **`--coverage`, `-fprofile-generate`, `-fsanitize=undefined` and `-fsanitize=fuzzer`** link with a downloaded toolchain.
- **Code from other compilers is reached through a contract.** Safe code no longer calls a library that WeaveC did not compile and that nothing describes. The C library is described already; for others, [write a contract](/guides/foreign-code/).
- **Bounds you do not declare are found.** Safe code can index a pointer that says nothing about its bound. The program [looks the bound up](/guides/safe-c/bounds/#when-you-declare-nothing) when it runs, and `weavec fix --bounds` can declare it for you. That includes strings you declared, strings the C library keeps, and files you mapped.
- **A cursor may stand at its end.** `while (r->cur < r->end) c = *r->cur++;` runs with nothing declared, and so do a function that takes a range and one that returns its end. A read through the end stops. See [a cursor and its end](/guides/safe-c/bounds/#a-cursor-and-its-end).
- **A block is not reused while a pointer to it is kept**, in [fast builds](/guides/builds/) too. A stale reference reads its own block, cleared, and never another object.
- **Allocation is faster in fast safe code.** Each thread keeps its own list of freed blocks for each type.
- **A checked conversion ends where its objects do.** A pointer made by one can no longer be indexed past the run of objects that was checked.
