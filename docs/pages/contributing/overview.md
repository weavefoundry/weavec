---
title: Contribute
description: How to report a problem, change the documentation, or change the compiler, and which changes need a design document first.
lead: Reports, tests, documentation and code are all welcome. Here is where each one starts.
moved:
  set-up-the-compiler: /contributing/development/
  read-the-design-before-changing-it: /contributing/overview/#change-the-compiler
  make-a-reviewable-change: /contributing/overview/#send-it
  improve-these-docs: /contributing/overview/#change-these-docs
---

## Report a problem

The most useful reports are:

- **A correct program that WeaveC stops,** or will not build.
- **A bug that it lets through.** Check [what can get past](/reference/guarantees/#what-can-get-past-the-guards) first.
- **An error or a page that did not help you.**

[Open an issue](https://github.com/weavefoundry/weavec/issues/new/choose) with the smallest program that shows it. For a security problem in WeaveC itself, follow the [security policy](https://github.com/weavefoundry/weavec/security/policy) instead.

## Change these docs

Every page has an **Edit page** link, which opens its source on GitHub. For anything larger than a sentence, [run the site on your machine](/contributing/website/). You do not need to build the compiler.

## Change the compiler

[The developer guide](/contributing/development/) goes from a clone to passing tests. [The architecture](/internals/architecture/) shows where things are.

Issues labeled [good first issue](https://github.com/weavefoundry/weavec/labels/good%20first%20issue) are small and well described. Leave a comment before you start on one.

Some changes need a design document, an RFC, before any code:

| Needs an RFC                                     | Does not                                     |
| ------------------------------------------------ | -------------------------------------------- |
| What is guarded, or when a guard may be left out | Fixing code so that it does what an RFC says |
| The allocator, the sweep or the shadow           | Error messages, the driver, the build and CI |
| A new annotation, or a new kind of report        | Tests and documentation                      |
| A rule of Safe C or Safe C++                     |                                              |

[The RFC process](/rfcs/process/) explains how. If you are not sure, ask in an issue first.

## Send it

- Add tests. [Which test to write](/contributing/development/#which-test-to-write) depends on what you changed.
- Update the guide or reference page that describes what changed.
- Give the pull request a [Conventional Commits](https://www.conventionalcommits.org/) title, such as `fix(runtime): keep errno across a sweep`.
- Leave `CHANGELOG.md` alone. It is generated.

[CONTRIBUTING.md](https://github.com/weavefoundry/weavec/blob/main/CONTRIBUTING.md) has the code style and the details.
