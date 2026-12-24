# Security policy

## Scope

WeaveC is a compiler that enforces memory safety, and a runtime that ships
inside the programs it builds. We consider the following to be security
issues:

- **A bad access that is not stopped**, in a guarded program, where the
  [safety guarantees](https://weavec.com/reference/guarantees/) say that it is.
  What that page lists as able to get past the guards is known, but please tell
  us if it is easier to reach than the page suggests.
- **Safe code that compiles and breaks its guarantees**: a use after free, an
  access outside an object or a data race in functions that the compiler
  accepted as safe.
- **A flaw in the runtime** that an attacker of a guarded program could use.
- **Memory-safety bugs in the compiler itself** that untrusted source code can
  trigger.
- **Vulnerabilities in the build or release process** (supply chain).

A correct program that WeaveC stops, a crash of the compiler on malformed input
that crosses no trust boundary, and performance problems are ordinary bugs.
Please file them as issues.

## Reporting

Please **do not** open a public issue for security vulnerabilities. Instead,
use GitHub's private vulnerability reporting:

https://github.com/weavefoundry/weavec/security/advisories/new

Include a minimal reproducer, the `weavec-cc --version` output, and your
assessment of impact. You will receive an acknowledgement within 5 business
days and a more detailed response within 14 days indicating the next steps.

## Supported versions

Until 1.0, only the latest release and `main` receive security fixes.

## Disclosure

We follow coordinated disclosure. We will work with you on a fix and a
timeline, credit you in the advisory unless you prefer otherwise, and publish
a GitHub Security Advisory when the fix is released.
