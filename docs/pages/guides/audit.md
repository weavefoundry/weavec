---
title: Audit what is trusted
description: Use WeaveC's audit to see which functions are not safe, which outside code a program believes, and where its safe code still relies on something unchecked.
lead: Safe code is only as good as what it believes. The audit lists all of it, so that you can review those parts and skip the rest.
keywords: [ledger, coverage, trusted code]
---

<!-- since 0.26.0 -->

The first line of the audit, and its lists of contracts, bounds and marks, come with the next version. Version %VERSION% prints the others under slightly different titles.
<!-- /since -->

## Run it

Have each compile write a [ledger](/reference/ledger/), then read them all:

```c title="jobs.c"
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct job {
  struct job *WEAVEC_OWNED next;
  struct job *previous; // refers back, and owns nothing
  int id;
};

WEAVEC_GUARDED static unsigned checksum(const void *data, size_t size) {
  const unsigned char *bytes = data;
  unsigned sum = 0;
  while (size--)
    sum = sum * 31 + *bytes++;
  return sum;
}

static struct job *WEAVEC_OWNED push(struct job *WEAVEC_OWNED head, int id) {
  struct job *job = malloc(sizeof *job);
  if (!job)
    return head;
  job->id = id;
  job->previous = NULL;
  job->next = head;
  if (job->next)
    job->next->previous = job;
  return job;
}

int main(void) {
  struct job *WEAVEC_OWNED head = NULL;
  for (int id = 0; id < 3; id++)
    head = push(head, id);
  while (head) {
    printf("%d %u\n", head->id, checksum(&head->id, sizeof head->id));
    struct job *WEAVEC_OWNED next = head->next;
    head->next = NULL;
    free(head);
    head = next;
  }
  return 0;
}
```

```console run
$ weavec-cc -O2 -fweavec-safe -fweavec-ledger=ledger/ jobs.c -o jobs
...
$ weavec audit ledger/
closed: every call that leaves the code WeaveC compiled has a contract (0 declared, 3 of the table)
2 of 3 functions safe

guarded functions (safe code that calls them trusts them; 'owns': a parameter or the result is WEAVEC_OWNED):
  jobs.c:11: checksum (guarded)
...
reference fields (a pointer stored into one marks its target, which waits for a sweep when it is released; the stores that mark):
  jobs.c:7: job.previous (2 marks)
...
```

A project with a `compile_commands.json` needs no ledgers: `weavec audit` alone [compiles each file once](/reference/weavec/#weavec-audit) and reads those.

The slash at the end of `ledger/` matters: it makes a directory, with one file for each object. When you compile and link in one command, as here, the object has a new name each time, so empty the directory before you build again. An empty section is good news.

## Read it

Start at the top, and work down in this order:

**Is it closed?** `closed` means that every call out of the code WeaveC compiled goes through a [contract](/guides/foreign-code/). If it is not, the audit lists the calls, with a contract you can start from.

**Which functions are not safe?** Safe code believes what these declare. Read each one as you would read an `unsafe` block in Rust. `owns` marks the ones to read first: they are trusted to hand over or release a block.

**What do safe functions still check the slow way?** Mostly pointers whose bound the compiler does not know. This is a question of speed, not of safety.

**Which pointers only refer?** Each reference field is listed with the number of stores that mark its target. A freed block that is marked waits for a sweep, so a long list here is the usual reason that a fast build is not as fast as you hoped. An owner, or an index, avoids it.

**What can other code change?** Objects shared through `std::shared_ptr`, classes marked `WEAVEC_ALIASED`, globals, and callables that hide what they hold. The rules follow each of these only so far.

### In C++

The audit of a C++ program is long, because of the standard library. Read it down to _shared members_ and _erased members_, and stop at _library functions fast units run without guards_. That list and the next, _allocations fast units could not type_, are about speed. They grow with the parts of the library you use, and need no review.

_Erased members_ are callables and the like, whose types do not say what they hold. If threads are involved, check that [the parameters they come from](/guides/safe-cxx/threads/#a-pool) are marked `WEAVEC_SENDS`.

### Names you did not write

A `.weavec.safe` at the end of a function's name is the body that safe callers use. Under the plain name, there is an entry that checks what guarded callers pass. Both come from the one function in your source.

## In review

Trust grows one helper at a time. The JSON form makes that visible in a pull request:

```sh
weavec audit --format=json ledger/ > audit.json
jq '.trusted | length' audit.json
```

A good check fails when `trusted` gets longer or `foreign.closed` becomes `false`. The person who added to it can then say why.

You can also just find the marks, since every exception is written in the source:

```sh
git grep -n -e WEAVEC_GUARDED -e WEAVEC_UNSAFE -e WEAVEC_FOREIGN
```

## Audit guarded code too

The audit is about safe code. For guarded code, the question is what was left out, and `-fweavec-summary` answers it. Every file should end with `0 unguarded`, apart from those with a [reviewed exception](/guides/unsafe/).
