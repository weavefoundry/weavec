---
title: Work with coding agents
description: Let a coding agent write or convert C and C++ against rules the compiler enforces, with instructions to copy, errors that carry their fix, and what to review yourself.
lead: An agent can write C and C++ quickly. With safe code, the compiler can tell it when it is wrong, in words that say what to do instead.
keywords: [AI, LLM, Claude, Copilot, Cursor, llms.txt]
---

Tests show an agent that something broke. A rule error names the line, the reason and the rewrite, before anything runs. That makes a loop an agent can work through on its own, and a much smaller change for you to review.

## Give it these instructions

Put this in your `AGENTS.md`, `CLAUDE.md` or its equivalent, and change the paths:

```md
## Memory safety

- Write new C and C++ as safe code. Files start with `#include <weavec.h>` and `WEAVEC_SAFE_FILE`.
- Before you write or convert any, read the rules: `weavec-cc --weavec-explain all`.
- After each edit, check the file: `weavec-cc -fsyntax-only -fweavec-safe <flags> <file>`.
- Each error names its rule and says what to write. For more, run
  `weavec-cc --weavec-explain <rule>`.
- Never silence a rule. Do not add `WEAVEC_UNSAFE`. Add `WEAVEC_GUARDED` only to a small
  helper that needs assembly, `setjmp` or a pointer from an integer, and say why in a comment.
- An `owner-leak`, `owner-moved` or `stale-borrow` in code that already worked is
  probably a real bug. Say so in your summary instead of only rewriting it.
- Run the tests on a checked build: `-g -O1 -fweavec-safe -fweavec-safe-checks=full`.
```

`--weavec-explain all` prints every rule with a rejected example and its rewrite. It is long, and worth it once in a session. `--weavec-explain safe-cxx` is a shorter start for C++.

## Give it output it can read

Errors come as text, or as SARIF, which Clang still calls unstable:

```sh
weavec-cc -fsyntax-only -fweavec-safe -fdiagnostics-format=sarif app.c
```

A program that stops can write its report as one line of JSON, with the kind, the stacks and the object:

```sh
WEAVEC_RT_REPORT_FORMAT=json WEAVEC_RT_REPORT_LOG=reports.jsonl ./build/tests
```

These pages are readable too. Add `.md` to any address, or fetch [llms.txt](/llms.txt) for the list and [llms-full.txt](/llms-full.txt) for all of it.

## Let the compiler do the dull part

Many errors ask for one annotation that the code already implies. The compiler can write those itself:

```sh
weavec-cc --weavec-fix ledger/
```

Run it before the agent starts on a conversion. [Convert existing C](/guides/convert-c/) and [Convert existing C++](/guides/convert-cxx/) show the whole process, and `--weavec-audit` prints the files in the order to take them: the ones with the fewest errors first.

## Porting from another language

Safe C and Safe C++ have a counterpart for most of what Rust expresses, so a port can keep its structure. [The table for Rust](/guides/safe-cxx/patterns/#coming-from-rust) shows which is which.

## What to review yourself

The compiler vouches for the rules, and nothing else. Look at:

- **What was exempted.** [The audit](/guides/audit/) lists each `WEAVEC_GUARDED` function. An agent under pressure reaches for one.
- **The contracts.** A [`WEAVEC_FOREIGN`](/guides/foreign-code/) declaration is believed. Compare it with the library's documentation.
- **What the code does.** A safe function can still compute the wrong answer.
