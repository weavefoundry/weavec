---
title: Adopt it on a codebase
description: A plan for bringing WeaveC to an existing C or C++ project, from the first build and a survey of what fails to CI, production and safer code.
lead: You can go from nothing to a guarded test run in an afternoon. This is the order that works well.
moved:
  2-survey-what-traps: /guides/adoption/#2-survey-what-fails
  3-read-each-report: /guides/reports/
  4-measure-the-cost: /guides/performance/
  5-keep-the-result-reproducible: /guides/adoption/#4-keep-it-that-way
---

## 1. Build all of it

[Switch the compiler](/guides/build-integration/) and build everything, not one component. Nothing in the source has to change, and the more code is guarded, the fewer places a bug can hide.

```sh
cmake -B build-weavec -DCMAKE_C_COMPILER=weavec-cc -DCMAKE_CXX_COMPILER=weavec-c++
cmake --build build-weavec
```

Keep your ordinary build beside it. You will want to compare.

## 2. Survey what fails

Run the tests. Any that fail with a [report](/guides/reports/) found something. The first run on a large program can find several problems at once, so collect them all before you fix one. In a build with `-fweavec-checks=report` each failing place reports once and the program goes on:

```sh
cmake -B build-survey -DCMAKE_C_COMPILER=weavec-cc -DCMAKE_CXX_COMPILER=weavec-c++ \
  -DCMAKE_C_FLAGS=-fweavec-checks=report -DCMAKE_CXX_FLAGS=-fweavec-checks=report
cmake --build build-survey
WEAVEC_RT_REPORT_LOG=$PWD/reports.log ctest --test-dir build-survey
grep 'weavec: summary' reports.log | sort | uniq -c | sort -rn
```

Fix from the top of that list. One bug often causes several entries. Take each to be [a real bug](/guides/reports/#is-it-a-real-bug) until you have read the code, because it almost always is.

## 3. Sort out the exceptions

A few reports will be on code that reads past an object on purpose. Put that code in a narrow [unsafe region](/guides/unsafe/). If a whole component cannot be guarded, such as one that runs without an operating system, compile it with `-fweavec-checks=none`. It still links with the rest.

## 4. Keep it that way

Run the guarded build in CI, with the default mode, so that a bad access fails the job. Keep the log:

```yaml
- run: ctest --test-dir build-weavec
  env:
    WEAVEC_RT_REPORT_LOG: ${{ github.workspace }}/reports.log
- uses: actions/upload-artifact@v7
  if: failure()
  with: { name: weavec-reports, path: reports.log }
```

Tests only check the paths they run. [Test and fuzz](/guides/testing/) helps you reach more of them.

## 5. Decide about production

A guarded program is built to be shipped. [Measure what it costs you](/guides/performance/) on your own workload, then decide between:

- shipping the whole program guarded, so that an attacker's overflow is a crash and a log entry;
- guarding everything except the few files that cannot pay;
- guarding only in tests.

[Ship a guarded program](/guides/deploy/) covers the runtime library, reports from the field, and what a crash looks like from outside.

## 6. Make the important parts safe

Guards catch a bug when it runs. [Safe C](/guides/safe-c/) and [Safe C++](/guides/safe-cxx/) catch most of them when you compile, and run faster. Start with new files, and with the code that reads input you do not control. WeaveC can [write much of the change for you](/guides/convert-c/).
