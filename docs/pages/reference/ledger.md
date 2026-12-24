---
title: Ledger and audit
description: The JSON record of what weavec-cc guarded, proved and left unguarded in each file, the summary line, and the audit that says what safe code trusts.
lead: The compiler's own record of what it checked in each file and what it did not, and the audit that reads it.
---

[Audit what is trusted](/guides/audit/) shows how to use both. This page describes the formats.

<!-- since 0.26.0 -->

Version %VERSION% writes older versions of both, without the lists of contracts and of bounds found.
<!-- /since -->

## The summary line

`-fweavec-summary` prints one line for each file:

```text
weavec: lookup.c: 5 accesses: 1 proven, 4 guarded, 0 unguarded
```

A file with safe functions adds more, as it applies:

```text
…; 7 of 9 functions safe; 4 owner and 2 reference fields; 12 bounds found; 2 calls the link must find
```

Fast safe files also count `typed allocation sites` and `typed releases`, whose blocks can be [reused at once](/guides/builds/), `trusted library functions`, which run without guards, and `reference marks`, the stores that make a freed block wait for a sweep.

At a link, the same flag prints what the safe files agreed on, and ends with `closed` when every call out of the code WeaveC compiled has a contract.

## The ledger

`-fweavec-ledger=<path>` writes the details as JSON. A path that ends in `/` is a directory, and each object gets `<object>.ledger.json` in it, which is what a parallel build needs. Any other path is a single file.

```json
{
  "schema": "weavec-ledger",
  "version": 18,
  "producer": { "name": "weavec-cc", "version": "%VERSION%" },
  "units": [
    {
      "source": "lookup.c",
      "object": "lookup.o",
      "summary": { "accesses": 5, "proven": 1, "guarded": 4, "unguarded": 0 },
      "functions": [ … ],
      "fields": [ … ],
      "foreign": [ … ],
      "rows": [
        {
          "function": "lookup", "display": "lookup",
          "file": "lookup.c", "line": 7, "column": 10,
          "operation": "load", "bytes": 4,
          "outcome": "guarded", "reason": "access"
        }
      ]
    }
  ]
}
```

The version goes up whenever the format changes.

### Rows

Each row is one access the compiler considered. `function` is the symbol and `display` its readable name. `operation` is `load`, `store`, `rmw` (atomic), `copy`, `set`, `lane` (part of a vector access) or `call:<name>`, for an argument of a library call. `bytes` is 0 when the size is only known when the program runs.

| Outcome     | Reason            | Meaning                                                                    |
| ----------- | ----------------- | -------------------------------------------------------------------------- |
| `guarded`   | `access`          | An inline check                                                            |
|             | `range`           | A check of a range whose length is computed                                |
|             | `string`          | A string, checked up to its terminator                                     |
|             | `checked-call`    | The call goes to the runtime's checked version of the function             |
|             | `typed-unbounded` | In a safe function, a pointer whose bound the compiler does not know       |
|             | `view`            | A `std::string_view` or `std::span` checked once, where it is made         |
| `proven`    | `in-bounds`       | Inside a local or a global, at an index that cannot leave it               |
|             | `dominated`       | An earlier guard covers the same bytes                                     |
|             | `merged`          | Checked together with nearby accesses                                      |
|             | `optimized`       | The optimizer removed the access                                           |
|             | `typed`           | In a safe function, compared with its pointer's bounds instead             |
|             | `believed`        | In fast safe code, a constant offset inside an object the rules keep valid |
|             | `trusted`         | In fast safe C++, library code that does its own checks                    |
| `unguarded` | `unsafe`          | In a `WEAVEC_UNSAFE` region, or a function marked `no_sanitize("address")` |

An access to a local or global at a constant offset inside it has no row.

### Lists

| List        | One entry for each                                                                                                                                                                                                                                  |
| ----------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `functions` | Function, with its `tier`: `safe`, `guarded`, `unsafe`, or `unsettled` for a safe function too large for the ownership check to finish. `owns` says a parameter or the result is `WEAVEC_OWNED`                                                     |
| `fields`    | Member that the rules treat specially, with its `kind`: `owner`, `reference`, `borrowed`, `counted`, `shared`, `erased`, `aliased`, `lock`, `locked` or `thread`. In C++, classes (`class`) and globals (`global`, `writable`, `thread-global`) too |
| `foreign`   | Function with a contract that the file calls: from the library table (`table`) or a `WEAVEC_FOREIGN` declaration (`declared`)                                                                                                                       |
| `expects`   | Function that safe code calls with no contract, which the link must find in code WeaveC compiled                                                                                                                                                    |
| `unchecked` | The same, called from code that is not safe                                                                                                                                                                                                         |
| `found`     | Declaration without a bound that safe code indexes, with the bound the compiler would write                                                                                                                                                         |
| `errors`    | Broken rule, with the fixes the compiler can make. `surveyed` marks those of code that is not safe yet                                                                                                                                              |

The `summary` object counts the accesses by result, the bounds found, the checked casts and union members, and `referenceMarks`: the stores that make a freed block wait for a sweep.

A file that fails to compile still writes a ledger of what was checked, with `"partial": true`.

## The audit

```sh
weavec-cc --weavec-audit build/ledger/
```

The audit reads ledgers, or directories of them, and prints what the program's safe code trusts:

1. whether the program is `closed`: every call that leaves the code WeaveC compiled has a contract;
2. how many functions are safe, and which are not;
3. the contracts in use, and the foreign calls without one;
4. the accesses and library calls of safe functions that are still checked the slower way, and why;
5. pointer members that refer to an object something else owns, and how many stores mark one;
6. members, globals and classes that safe code cannot follow all the way: shared, erased, aliased, or writable by code that is not safe.

With ledgers written under `-fweavec-safe-survey` it also prints a plan for making the program safe. `--format=json` writes the same as `weavec-audit` JSON, version 13.
