---
title: Work with coding agents
description: Let a coding agent write, convert or port code to memory-safe C and C++. One command checks the project in seconds, errors say what to write, and nothing can be exempted without you noticing.
lead: An agent can write C and C++ quickly. Safe C and Safe C++ tell it when it is wrong, in seconds and in words that say what to do instead.
keywords: [AI, LLM, Claude, Copilot, Cursor, Codex, llms.txt, AGENTS.md, CLAUDE.md, rewrite in Rust]
---

Tests show an agent that something broke. A rule error names the line, the reason and the rewrite, before anything runs. That makes a loop an agent can work through on its own, and leaves you less to review.

<!-- since 0.26.0 -->

Version %VERSION% does not have the `weavec` command. There, check a file with `weavec-cc -fsyntax-only -fweavec-safe <flags> <file>`, and explain a rule with `weavec-cc --weavec-explain <rule>`.
<!-- /since -->

## Start a project

```sh
weavec new app            # Safe C++; --lang=c for Safe C
cd app
cmake --preset checked    # once
weavec check
```

`weavec new` writes a small program that builds, a test, and an `AGENTS.md`. Give the agent its task there.

For a project that exists, append the same instructions to its `AGENTS.md`, `CLAUDE.md` or whatever your agent reads:

```sh
weavec agents >> AGENTS.md
```

This is what they say:

<!-- include resources/safe/agents.md -->

## The loop

The agent edits, runs [`weavec check`](/reference/weavec/#weavec-check), and reads what it prints:

```console
$ weavec check
src/cache.cpp:41:11: error: 'entry' points into 'entries_', which 'push_back' may have changed [weavec-safe:stale-borrow]
   41 |     touch(entry);
      |           ^
src/cache.cpp:40:14: note: changed here; take 'entry' again after this, or keep an index instead of a reference
   40 |     entries_.push_back(e);
      |              ^

weavec: 1 error from 1 cause in 1 file (14 compiles checked, 13 unchanged; 0.6 s)
weavec: 'weavec explain stale-borrow c++' has the rule and examples
```

This is what `cargo check` is to Rust: the whole project, each error once, in the time it takes to parse what changed. `--format=json` prints the same as data, with the edits that fix each error. When an error asks for one annotation that the code already implies, `weavec fix` writes it.

When the check passes, the tests run on [a checked build](/guides/builds/), which stops at what no rule can decide ahead of time. A program that stops can write its report as one line of JSON, with the kind, the stacks and the object:

```sh
WEAVEC_RT_REPORT_FORMAT=json WEAVEC_RT_REPORT_LOG=reports.jsonl ctest --preset checked
```

These pages are readable too. Add `.md` to any address, or fetch [llms.txt](/llms.txt) for the list and [llms-full.txt](/llms-full.txt) for all of it.

## Keep it inside the rules

An agent that has failed twice reaches for a way out, and `WEAVEC_GUARDED` is one word. Close it, in the instructions and in CI:

```sh
weavec check --deny-exempt
```

This fails if anything is outside the rules: a `WEAVEC_GUARDED` or `WEAVEC_UNSAFE` function, or a contract for a foreign library that nobody checked. If the project needs a few, keep them in one place and allow that:

```sh
weavec check --allow-exempt=src/platform
```

It is `#![forbid(unsafe_code)]`, for a project instead of a crate.

## Rewrite a codebase

If you are thinking of an agent that rewrites a C or C++ codebase in Rust, consider the same rewrite to Safe C++ or Safe C. What the compiler promises is close: no use after free, no access out of bounds, no undefined behavior, and in C++ no data race. [Safety guarantees](/reference/guarantees/) says exactly what. What differs is how you get there:

- **The program runs the whole time.** You convert one file, or one function, and link it with the rest. The other files are [guarded](/getting-started/introduction/) meanwhile, so they are checked too, when they run.
- **There is no boundary to design.** The converted code has the same types, headers, ABI, build system and debugger. Nothing goes through a foreign function interface.
- **The tests stay the same.** They need no port, and they tell you whether the rewrite behaves as the original did.

An order that works well:

1. Compile everything with `weavec-cc` and run the tests. Fix what the guards find. These are bugs today.
2. Run `weavec fix`, and commit what it wrote. [Convert existing C](/guides/convert-c/) and [Convert existing C++](/guides/convert-cxx/) show what it does.
3. Run `weavec audit`. It lists the files in the order to take them, the ones with the fewest errors first.
4. Give the agent one file at a time: make it pass `weavec check <file>`, add `WEAVEC_SAFE_FILE` after its includes, run the tests, commit.
5. In CI, run `weavec check --as-built`, which checks the converted files only, until none is left. Then add `-fweavec-safe` to the build, and check with `--deny-exempt`.

Ask for a conversion that keeps the design first. Redesign afterwards, with the compiler's help.

A port from another language can keep its structure as well. [The table for Rust](/guides/safe-cxx/patterns/#coming-from-rust) shows what Safe C++ has for each thing Rust expresses.

## What to review yourself

The compiler vouches for the rules, and nothing else. Look at:

- **What was exempted.** [The audit](/guides/audit/) lists each `WEAVEC_GUARDED` function.
- **The contracts.** A [`WEAVEC_FOREIGN`](/guides/foreign-code/) declaration is believed. Compare it with the library's documentation.
- **What the errors were.** An `owner-leak`, `owner-moved` or `stale-borrow` in code that already worked is probably a real bug. Ask the agent to report those, and not only to rewrite them.
- **What the code does.** A safe function can still compute the wrong answer.
