---
title: Roadmap
description: What WeaveC does today, what is being worked on, and what may come later.
lead: What works today, what is being worked on, and what may come later.
moved:
  now-rfc-0058--no-reuse-while-referenced: /rfcs/0058-no-reuse-while-referenced/
---

## Today

- **Guarded C and C++.** Every access is checked, on macOS and Linux. This is the most mature part. It is tried on a corpus of open source projects with every change.
- **Safe C.** Ownership is checked when the code compiles. Bounds, casts and unions are mostly checked when it runs.
- **Safe C++.** Borrows, moves and threads are checked when the code compiles.
- **Conversion in place.** Surveys, fixes that the compiler writes, and an audit of what is trusted.

WeaveC is 0.x software. Expect flags and formats to change between minor versions, and read [the release notes](/project/releases/) before you update.

## In progress

Work in progress is written up in [design documents](/rfcs/), with the measurements that decide whether each one is finished. The latest is [RFC 0058](/rfcs/0058-no-reuse-while-referenced/), which stops the fast build from reusing a block while something still points to it. What remains is to measure it on more platforms, and to lower what it costs in memory.

The [engineering roadmap](https://github.com/weavefoundry/weavec/blob/main/docs/roadmap.md) in the repository tracks each step.

## Later

These have no dates:

- Windows.
- Signed and notarized downloads for macOS, and packages for Debian and Fedora.
- Objective-C, which passes through unchecked today.
- Checks for objects that a program's own allocator carves out of larger blocks.
- Hardware memory tagging, on processors that have it.
- Catching a block that is freed by one thread between another's check and its access.

## Have a say

Tell us what stops you from using WeaveC, in [an issue](https://github.com/weavefoundry/weavec/issues). To propose a change to the design, see [the RFC process](/rfcs/process/).
