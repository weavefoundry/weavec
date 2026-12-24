---
title: Reference
description: Look up a WeaveC option, report, environment variable, annotation or rule, and read exactly what is guaranteed and on which platforms.
lead: Look something up. To learn how to do something, start with the guides.
---

## Look up

|                                                |                                                                                        |
| ---------------------------------------------- | -------------------------------------------------------------------------------------- |
| [Command line](/reference/cli/)                | Every option of `weavec-cc` and `weavec-c++`, and the commands that audit and fix code |
| [Reports](/reference/reports/)                 | Every kind of failure, its usual causes, and the JSON form                             |
| [Runtime and environment](/reference/runtime/) | The `WEAVEC_RT_…` variables, sweeps and counters                                       |
| [Ledger and audit](/reference/ledger/)         | The record of what was checked, and what safe code trusts                              |
| [weavec.h](/reference/annotations/)            | Every annotation                                                                       |
| [Rules](/reference/rules/)                     | What Safe C and Safe C++ reject, one page for each, with the rewrite                   |

## Read closely

|                                                    |                                                              |
| -------------------------------------------------- | ------------------------------------------------------------ |
| [Safety guarantees](/reference/guarantees/)        | What is caught, what can get past, and what it depends on    |
| [The precise statement](/reference/specification/) | Each guarantee with its label and its assumptions            |
| [Undefined behavior](/reference/undefined/)        | What safe code does with each case C and C++ leave undefined |
| [Compatibility](/reference/compatibility/)         | Platforms, languages, and what a program can notice          |

[Troubleshooting](/reference/troubleshooting/) goes from a message or a symptom to its fix.

## From the terminal

The compiler carries some of this with it:

```sh
weavec-cc --help-weavec              # every option
weavec-cc --weavec-explain           # the list of rules
weavec-cc --weavec-explain escape    # one rule, with examples
```

Add `.md` to the address of any page here for its Markdown. [llms.txt](/llms.txt) lists them all.
