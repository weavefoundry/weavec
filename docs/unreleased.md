<!-- Shown above the release notes until version 0.26.0 is out. Then replace
     the version here and the text below with what comes after it. -->

## On the main branch

These come with the next version. The pages they changed say so. To use them now, [build from source](/getting-started/installation/#build-from-source).

- **`weavec check` checks a project.** One command, [`weavec`](/reference/weavec/), checks every file of a project against the rules in seconds, without a build, and prints each cause once, as text or JSON. `weavec fix`, `weavec audit` and `weavec explain` take the place of `weavec-cc --weavec-fix`, `--weavec-audit` and `--weavec-explain`, and find the project themselves. `weavec new` starts one.
- **Instructions for coding agents** come with the compiler: `weavec agents` [prints them](/guides/agents/), and `weavec check --deny-exempt` keeps an agent from switching the rules off.
- **`--coverage`, `-fprofile-generate`, `-fsanitize=undefined` and `-fsanitize=fuzzer`** link with a downloaded toolchain.
- **Code from other compilers is reached through a contract.** Safe code no longer calls a library that WeaveC did not compile and that nothing describes. The C library is described already; for others, [write a contract](/guides/foreign-code/).
- **Bounds you do not declare are found.** Safe code can index a pointer that says nothing about its bound. The program [looks the bound up](/guides/safe-c/bounds/#when-you-declare-nothing) when it runs, and `weavec fix --bounds` can declare it for you.
- **A block is not reused while a pointer to it is kept**, in [fast builds](/guides/builds/) too. A stale reference reads its own block, cleared, and never another object.
- **Allocation is faster in fast safe code.** Each thread keeps its own list of freed blocks for each type.
- **A checked conversion ends where its objects do.** A pointer made by one can no longer be indexed past the run of objects that was checked.
