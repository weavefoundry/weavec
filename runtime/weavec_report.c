/*===- weavec_report.c - Reports ----------------------------------*- C -*-===*\
|*
|* Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
|* See LICENSE for license information.
|* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
|*
|*===----------------------------------------------------------------------===*|
|*
|* RFC 0035 section 5.3, RFC 0040 section 5. A failure prints
|*
|*   weavec: <kind> at <file>:<line>:<column>: <what>
|*       #0 <pc> in <function> <file>:<line>:<column>
|*       ...
|*   weavec: <the object the address lies in or near>
|*       #0 ... (a heap block's release and allocation)
|*   weavec: summary: <kind> at <location> in <function> (thread T<n>)
|*
|* to stderr (or WEAVEC_RT_REPORT_LOG), or one line of JSON under
|* WEAVEC_RT_REPORT_FORMAT=json (section 6), and traps; under
|* -fweavec-checks=report it prints a site once and the program goes on,
|* with no guarantee. With WEAVEC_RT_ABORT=1 a report traps too. A bad
|* release (section 5.5) and a failed check of the C++ library stop the
|* program in every mode. A report is formatted in a buffer of the
|* runtime's under a lock, and written at once.
|*
|* __weavec_rt_trapping (RFC 0033, section 6.1) runs before every trap of a
|* failure: a trap the program has blocked or catches would otherwise repeat
|* forever on Darwin instead of ending the program.
|*
\*===----------------------------------------------------------------------===*/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1 /* glibc's REG_ERR and REG_RIP */
#endif

#include "weavec_rt.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/ucontext.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <pthread/introspection.h>
#endif
#include <string.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <link.h>
#include <sys/syscall.h>
#include <sys/auxv.h>
#endif

/*===-- Report mode's sites -------------------------------------------------===*/

/* The sites already reported, as 64-bit hashes of (kind, file, line,
 * column) in an open-addressing table; 0 marks a free slot. When the table
 * is full every further failure is printed, which is harmless. */
enum { SiteSlots = 4096 };
static unsigned long long reportedSites[SiteSlots];

static unsigned long long hashText(unsigned long long hash, const char *text) {
  const unsigned char *byte = (const unsigned char *)(text ? text : "");
  for (; *byte; ++byte)
    hash = (hash ^ *byte) * 1099511628211ULL;
  return (hash ^ 0xffU) * 1099511628211ULL;
}

/* True the first time a site is seen; safe under concurrent reports. */
static int firstReport(unsigned long long hash) {
  unsigned probe;
  hash = hash != 0 ? hash : 1;
  for (probe = 0; probe < SiteSlots; ++probe) {
    unsigned long long *slot = &reportedSites[(hash + probe) % SiteSlots];
    unsigned long long seen = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
    if (seen == 0) {
      if (__atomic_compare_exchange_n(slot, &seen, hash, 0, __ATOMIC_ACQ_REL,
                                      __ATOMIC_ACQUIRE))
        return 1;
    }
    if (seen == hash)
      return 0;
  }
  return 1;
}

/*===-- Settings ------------------------------------------------------------===*/

/* Read in a constructor, never while reporting: a check can fail in a
 * function the C library calls with its environment lock held, and
 * `getenv` takes it again. WEAVEC_RT_ABORT=1;
 * WEAVEC_RT_REPORT_FORMAT=json; WEAVEC_RT_REPORT_LOG=<path>: every report is
 * appended to that file and not printed (RFC 0033, section 6.3: a test that
 * captures standard error sees only the program's own output). */
static int abortSetting;
static int jsonSetting;
static char reportLog[1024];

__attribute__((constructor)) static void readReportSettings(void) {
  const char *value = getenv("WEAVEC_RT_ABORT");
  const char *path;
  abortSetting = value != NULL && strcmp(value, "1") == 0;
  value = getenv("WEAVEC_RT_REPORT_FORMAT");
  jsonSetting = value != NULL && strcmp(value, "json") == 0;
  /* A set-user-ID or set-group-ID program does not write where its
   * environment says. */
#if defined(__APPLE__)
  if (issetugid())
    return;
#else
  if (getauxval(AT_SECURE) != 0)
    return;
#endif
  path = getenv("WEAVEC_RT_REPORT_LOG");
  if (path != NULL && strlen(path) < sizeof reportLog)
    memcpy(reportLog, path, strlen(path) + 1);
}

/* Writes a report to the log, or else to stderr, in one write. */
static void emit(const char *text, size_t size) {
  int fd = -1;
  long written;
  if (reportLog[0] != 0)
    fd = open(reportLog, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW,
              0644);
  written = (long)write(fd >= 0 ? fd : 2, text, size);
  (void)written;
  if (fd >= 0)
    (void)close(fd);
}

void __weavec_rt_trapping(void) {
  static const int Traps[2] = {SIGTRAP, SIGILL};
  sigset_t traps;
  int i;
  sigemptyset(&traps);
  for (i = 0; i < 2; ++i) {
    struct sigaction action;
    sigaddset(&traps, Traps[i]);
    /* A handler the program installed (a crash reporter) still runs; an
     * ignored trap would repeat forever. */
    if (sigaction(Traps[i], NULL, &action) == 0 &&
        (action.sa_flags & SA_SIGINFO) == 0 && action.sa_handler == SIG_IGN) {
      memset(&action, 0, sizeof action);
      action.sa_handler = SIG_DFL;
      (void)sigaction(Traps[i], &action, NULL);
    }
  }
  (void)pthread_sigmask(SIG_UNBLOCK, &traps, NULL);
}

static __attribute__((noreturn)) void trapNow(void) {
  __weavec_rt_trapping();
  __builtin_trap();
}

/*===-- Text ----------------------------------------------------------------===*/

/* Text being written. The runtime formats its own numbers: a program may
 * define snprintf (an embedded printf without %ll). */
struct Line {
  char *at;
  char *end;
};

static void put(struct Line *line, const char *text) {
  while (text != NULL && *text != 0 && line->at < line->end)
    *line->at++ = *text++;
}

static void putUnsigned(struct Line *line, unsigned long long value,
                        unsigned base) {
  char digits[24];
  unsigned count = 0;
  do {
    digits[count++] = "0123456789abcdef"[value % base];
    value /= base;
  } while (value != 0);
  while (count != 0 && line->at < line->end)
    *line->at++ = digits[--count];
}

static void putHex(struct Line *line, unsigned long long value) {
  put(line, "0x");
  putUnsigned(line, value, 16);
}

/* A string in JSON, quoted; null as `null`. */
static void putJson(struct Line *line, const char *text) {
  if (text == NULL) {
    put(line, "null");
    return;
  }
  put(line, "\"");
  for (; *text != 0 && line->at + 6 < line->end; ++text) {
    const unsigned char c = (unsigned char)*text;
    if (c == '"' || c == '\\') {
      *line->at++ = '\\';
      *line->at++ = (char)c;
    } else if (c < 0x20) {
      put(line, "\\u00");
      *line->at++ = "0123456789abcdef"[c >> 4];
      *line->at++ = "0123456789abcdef"[c & 15];
    } else {
      *line->at++ = (char)c;
    }
  }
  put(line, "\"");
}

/* `name` (`,"field":`) and the value, a number or a quoted address. */
static void putNumber(struct Line *line, const char *name,
                      unsigned long long value) {
  put(line, name);
  putUnsigned(line, value, 10);
}

static void putJsonHex(struct Line *line, const char *name,
                       unsigned long long value) {
  put(line, name);
  put(line, "\"");
  putHex(line, value);
  put(line, "\"");
}

/* The length of the program's own name in `name`. The compiler gives a safe
 * function's body, and the copies it makes of a function, names of their own:
 * `f.weavec.safe`, or `f(int) (.weavec.safe)` and `f(int) [clone .weavec]
 * [clone .safe]` as demanglers write them. */
static size_t ownName(const char *name) {
  const char *const at = strstr(name, ".weavec");
  size_t length;
  if (at == NULL || (at[7] != '.' && at[7] != ']'))
    return strlen(name);
  length = (size_t)(at - name);
  if (length > 7 && strncmp(at - 7, "[clone ", 7) == 0)
    length -= 7;
  else if (length > 1 && at[-1] == '(')
    length -= 1;
  while (length > 0 && name[length - 1] == ' ')
    --length;
  return length;
}

/* A C++ name demangled by the C++ library's own __cxa_demangle, when the
 * process has one (RFC 0039 section 8). */
static void putFunction(struct Line *line, const char *name) {
  typedef char *Demangle(const char *, char *, size_t *, int *);
  static Demangle *demangle;
  static int looked;
  char own[1024];
  char *plain = NULL;
  int status = -1;
  size_t length;
  if (name == NULL) {
    put(line, "?");
    return;
  }
  length = ownName(name);
  if (length < sizeof own && name[length] != 0) {
    memcpy(own, name, length);
    own[length] = 0;
    name = own;
  }
  if (!looked) {
    demangle = (Demangle *)dlsym(RTLD_DEFAULT, "__cxa_demangle");
    looked = 1;
  }
  if (demangle != NULL && strncmp(name, "_Z", 2) == 0)
    plain = demangle(name, NULL, NULL, &status);
  put(line, plain != NULL && status == 0 ? plain : name);
  free(plain);
}

/*===-- The report being written --------------------------------------------===*/

struct Stack {
  unsigned count;
  unsigned thread;
  /* Where its frames are in `symbols`. */
  unsigned first;
  uintptr_t pc[WeavecRtReportFrames];
};

enum { NoMemory, HeapMemory, StackMemory, GlobalMemory, Destination };
/* RFC 0056: what a found bound came from. */
enum { NotFound, FoundRecord, FoundNothing, FoundReleased };

/* One report's facts, from which its text or JSON is written. */
static struct Report {
  const char *kind;
  int proven;
  int writes;
  /* The failing access, or its release (`op` "free" and so on). */
  const char *op;
  uint64_t width;
  uintptr_t address;
  /* The location: the site's, or the stack's first frame's. */
  const char *file;
  unsigned line;
  unsigned column;
  /* A fault's instruction, which its first line names (RFC 0037 §6). */
  uintptr_t pc;
  char what[640];
  /* A line before the object's (a color mismatch's root). */
  char note[256];
  /* RFC 0056: a line that says where a found bound came from, and whether
   * the object's paragraph is what it was found in. */
  char found[400];
  int foundIn;
  /* The found bound, for the JSON form: what gave it (FoundRecord and the
   * others) and the declaration the question was about. */
  int foundFrom;
  uintptr_t foundLo;
  uintptr_t foundHi;
  const char *foundDeclaration;
  const char *message;
  /* RFC 0057: the place the contract of the call at the site is declared
   * at (a second record after the site's), and whether the report is of a
   * contract at all (`foreign-overflow`, whose contract may be a row of
   * the library table). */
  const struct __weavec_rt_site *contract;
  int foreign;
  struct Stack stack;
  /* The object paragraphs. */
  int memory;
  char object[1024];
  struct weavecRtHeapObject heap;
  struct Stack released;
  struct Stack allocated;
  /* A fortified call's destination [lo, hi). */
  uintptr_t lo;
  uintptr_t hi;
  /* A frame's function, local and locals; a global's name and location. */
  const struct __weavec_rt_frame *frame;
  uintptr_t frameBase;
  int local;
  const struct __weavec_rt_global *global;
  /* RFC 0065: lost blocks. */
  const struct weavecRtLeak *leak;
  /* RFC 0051: the location is the first frame that has one (a full stack
   * faults in a prologue, which has no line). */
  int locate;
} report;

static WeavecRtLock reportLock;
static int reportOwner = -1;
static struct weavecRtFrameInfo symbols[3 * WeavecRtReportFrames];
static char reportText[65536];

/* The thread `n`, with its name when it is the calling one's (the main
 * thread's is the program's). */
static void putThread(struct Line *line, unsigned n) {
  char name[64];
  putNumber(line, "T", n);
  if (n != 0 && n == weavecRtThread() &&
      pthread_getname_np(pthread_self(), name, sizeof name) == 0 &&
      name[0] != 0) {
    put(line, " '");
    put(line, name);
    put(line, "'");
  }
}

static const struct weavecRtSymbol *innermost(const struct Stack *stack) {
  return stack->count != 0 ? &symbols[stack->first].lines[0] : NULL;
}

/* Whether the frame `i` of `stack` is the entry that called the body of its
 * own function, the frame before it: one call of the program. */
static int entryOf(const struct Stack *stack, unsigned i) {
  const struct weavecRtFrameInfo *const frame = &symbols[stack->first + i];
  const struct weavecRtFrameInfo *body;
  const char *inner;
  const char *outer;
  size_t length;
  if (i == 0 || frame->count != 1)
    return 0;
  body = frame - 1;
  if (body->count == 0)
    return 0;
  inner = body->lines[body->count - 1].function;
  outer = frame->lines[0].function;
  if (inner == NULL || outer == NULL)
    return 0;
  length = ownName(inner);
  return inner[length] != 0 && strlen(outer) == length &&
         strncmp(inner, outer, length) == 0;
}

/* A stack's frames: `    #<i> <pc> in <function> <file>:<line>:<column>`,
 * an inlined call's lines under one number. */
static void putStack(struct Line *line, const struct Stack *stack) {
  unsigned i;
  unsigned k;
  unsigned number = 0;
  for (i = 0; i < stack->count; ++i) {
    const struct weavecRtFrameInfo *frame = &symbols[stack->first + i];
    if (entryOf(stack, i))
      continue;
    for (k = 0; k < frame->count; ++k) {
      const struct weavecRtSymbol *symbol = &frame->lines[k];
      putNumber(line, "    #", number);
      put(line, " ");
      putHex(line, stack->pc[i]);
      put(line, " in ");
      putFunction(line, symbol->function);
      put(line, " ");
      if (symbol->file != NULL) {
        put(line, symbol->file);
        putNumber(line, ":", symbol->line);
        if (symbol->column != 0) {
          putNumber(line, ":", symbol->column);
        }
      } else {
        put(line, "(");
        put(line, frame->module != NULL ? frame->module : "?");
        put(line, "+");
        putHex(line, frame->offset);
        put(line, ")");
      }
      put(line, "\n");
    }
    ++number;
  }
}

static void putJsonStack(struct Line *line, const struct Stack *stack) {
  unsigned i;
  unsigned k;
  const char *comma = "";
  put(line, "[");
  /* (Frames that do not fit leave room to end the line as JSON.) */
  for (i = 0; i < stack->count && line->end - line->at > 8192; ++i) {
    const struct weavecRtFrameInfo *frame = &symbols[stack->first + i];
    if (entryOf(stack, i))
      continue;
    for (k = 0; k < frame->count; ++k) {
      const struct weavecRtSymbol *symbol = &frame->lines[k];
      char name[512];
      struct Line function = {name, name + sizeof name - 1};
      putFunction(&function, symbol->function);
      *function.at = 0;
      put(line, comma);
      putJsonHex(line, "{\"pc\":", stack->pc[i]);
      put(line, ",\"module\":");
      putJson(line, frame->module);
      putJsonHex(line, ",\"offset\":", frame->offset);
      put(line, ",\"function\":");
      putJson(line, symbol->function != NULL ? name : NULL);
      put(line, ",\"file\":");
      putJson(line, symbol->file);
      putNumber(line, ",\"line\":", symbol->line);
      putNumber(line, ",\"column\":", symbol->column);
      put(line, k + 1 < frame->count ? ",\"inlined\":true}"
                                     : ",\"inlined\":false}");
      comma = ",";
    }
  }
  put(line, "]");
}

/* A heap block's stack from the store, or none. */
static void loadStack(struct Stack *stack, uint32_t id) {
  stack->count = weavecRtStackGet(id, stack->pc, WeavecRtHeapFrames,
                                  &stack->thread);
}

/* Why a heap block has no stack: this one was not kept, the environment
 * says to keep none, or the program keeps none unless it is asked (one with
 * a safe function, RFC 0042 section 9), and then how to ask. */
static const char *noStack(void) {
  if (weavecRtHeapStacks != 0)
    return " where no stack was recorded";
  return weavecRtHeapStacksSet
             ? " (not recorded: WEAVEC_RT_HEAP_STACKS=0)"
             : " (not recorded: run with WEAVEC_RT_HEAP_STACKS=8 for its "
               "stack)";
}

/* `, released by thread T<n>:` (its stack follows), or that it was not
 * recorded. */
static void putWhose(struct Line *line, const char *what,
                     const struct Stack *stack) {
  if (stack->count != 0) {
    put(line, ", ");
    put(line, what);
    put(line, " by thread ");
    putThread(line, stack->thread);
    put(line, ":");
    return;
  }
  put(line, "; it was ");
  put(line, what);
  put(line, noStack());
}

/*===-- Objects (sections 5.2 to 5.4) ---------------------------------------===*/

/* Where `address` lies relative to [lo, hi): `<n> bytes after the`, ... */
static void putPlace(struct Line *line, uintptr_t address, uintptr_t lo,
                     uintptr_t hi) {
  if (address >= hi && hi > lo) {
    putUnsigned(line, address - hi, 10);
    put(line, " bytes after ");
  } else if (address < lo) {
    putUnsigned(line, lo - address, 10);
    put(line, " bytes before ");
  } else {
    putUnsigned(line, address - lo, 10);
    put(line, " bytes inside ");
  }
}

/* The heap paragraph of an address the allocator knows. */
static int describeHeap(uintptr_t address) {
  struct weavecRtHeapObject *object = &report.heap;
  struct Line line = {report.object, report.object + sizeof report.object - 1};
  *object = weavecRtHeapObjectAt(address);
  if (!object->found)
    return 0;
  report.memory = HeapMemory;
  loadStack(&report.allocated, object->allocated);
  if (!object->live)
    loadStack(&report.released, object->released);
  putHex(&line, address);
  put(&line, " is ");
  /* RFC 0039 section 5: past the elements, which end at the first container
   * granule (or inside the partial one before it). */
  if (object->live && address < object->base + object->size &&
      (*weavecRtShadowOf(address) == WeavecRtShadowContainer ||
       *weavecRtShadowOf((address | 15) + 1) == WeavecRtShadowContainer)) {
    uintptr_t end = object->base;
    while (*weavecRtShadowOf(end) != WeavecRtShadowContainer)
      end += 16;
    if (end > object->base && !weavecRtShadowFull(*weavecRtShadowOf(end - 16)))
      end -= 16 - weavecRtShadowBytes(*weavecRtShadowOf(end - 16));
    putUnsigned(&line, address >= end ? address - end : 0, 10);
    put(&line, " bytes past the elements of a container in the ");
  } else if (address == object->base && report.op != NULL &&
             report.width == 0) {
    put(&line, "the "); /* (a release) */
  } else {
    putPlace(&line, address, object->base, object->base + object->size);
    put(&line, "the ");
  }
  putUnsigned(&line, object->size, 10);
  put(&line, object->mapping ? "-byte mapping "
             : object->live  ? "-byte heap object "
                             : "-byte heap block ");
  /* RFC 0054 section 1.2: of the type its allocation or a conversion gave
   * it. */
  if (object->type != 0) {
    put(&line, "of type '");
    put(&line, weavecRtLayoutName(weavecRtTypeLayout(object->type)));
    put(&line, "' ");
  }
  put(&line, "at ");
  putHex(&line, object->base);
  if (object->live)
    putWhose(&line, "allocated", &report.allocated);
  else
    putWhose(&line, object->mapping ? "unmapped" : "released",
             &report.released);
  *line.at = 0;
  return 1;
}

int weavecRtReadable(uintptr_t at) {
#if defined(__APPLE__)
  unsigned char byte;
  vm_size_t got = 0;
  return vm_read_overwrite(mach_task_self(), at, 1, (vm_address_t)&byte,
                           &got) == KERN_SUCCESS;
#else
  /* The kernel reads the set before it finds that no call has this number. */
  const int saved = errno;
  const uintptr_t word = at & ~(uintptr_t)7;
  const int readable =
      syscall(SYS_rt_sigprocmask, ~0, word, NULL, 8) == -1 && errno != EFAULT;
  errno = saved;
  return readable;
#endif
}

/* The base of the frame whose left redzone (or returned shadow) holds the
 * 32-byte boundary `at`, which holds the frame word. A left redzone is 64
 * bytes: its upper half may still hold the word of a frame that began there
 * before, so the walk goes on down while the boundary below has the same
 * shadow and the word too. */
static uintptr_t frameBase(uintptr_t at, uintptr_t bottom) {
  const unsigned char value = *weavecRtShadowOf(at);
  while (at - 32 >= bottom && at - 32 < at &&
         *weavecRtShadowOf(at - 32) == value &&
         *(const uintptr_t *)(at - 32) == WeavecRtFrameMagic)
    at -= 32;
  return at;
}

/* Whether the `size` bytes at `lo`, where a frame keeps a local, are in its
 * lifetime: they are addressable, and what follows them is not. (Locals that
 * are never alive together share the frame's bytes.) */
static int isAlive(uintptr_t lo, uint64_t size) {
  uint64_t i;
  unsigned char value;
  if (size == 0 || lo % 16 != 0 || !weavecRtInWindow(lo) ||
      !weavecRtInWindow(lo + size))
    return 0;
  for (i = 0; i + 16 <= size; i += 16)
    if (!weavecRtShadowFull(*weavecRtShadowOf(lo + i)))
      return 0;
  value = *weavecRtShadowOf(lo + i);
  if (size % 16 == 0)
    return weavecRtShadowPoison(value);
  return !weavecRtShadowFull(value) && !weavecRtShadowPoison(value) &&
         weavecRtShadowBytes(value) == size % 16;
}

/* RFC 0040 section 5.3: the frame that holds a stack address. Below the
 * address, at the first 32-byte boundary whose shadow is a left redzone or a
 * returned frame's, the two words a frame stores name its descriptor. */
static int describeFrame(uintptr_t address) {
  const uintptr_t bottom = weavecRtStackBottom();
  const uintptr_t top = weavecRtStackTop();
  const int own = top != 0 && address >= bottom && address < top;
  uintptr_t at = address & ~(uintptr_t)31;
  unsigned steps;
  const struct __weavec_rt_frame *frame = NULL;
  struct Line line = {report.object, report.object + sizeof report.object - 1};
  uint32_t i;
  int nearest = -1;
  int alive = 0;
  uint64_t distance = ~(uint64_t)0;
  if (!weavecRtShadowReady() || !weavecRtInWindow(address))
    return 0;
  for (steps = 0; steps < 65536 && (!own || at >= bottom); ++steps, at -= 32) {
    const unsigned char value = *weavecRtShadowOf(at);
    const uintptr_t *words = (const uintptr_t *)at;
    if (value != WeavecRtShadowStackLeft && value != WeavecRtShadowReturned)
      continue;
    /* (Another thread's stack may have been unmapped since its shadow was
     * written.) */
    if (!own && !weavecRtReadable(at))
      return 0;
    if (words[0] != WeavecRtFrameMagic)
      continue;
    at = frameBase(at, own ? bottom : at);
    frame = (const struct __weavec_rt_frame *)((const uintptr_t *)at)[1];
    if (!weavecRtFrameKnown(frame) || address >= at + frame->reserved + 64)
      return 0;
    break;
  }
  if (frame == NULL)
    return 0;
  report.memory = StackMemory;
  report.frame = frame;
  report.frameBase = at;
  /* The local the address lies in, or nearest; of those that share bytes, one
   * that is alive. */
  for (i = 0; i < frame->objects; ++i) {
    const uintptr_t lo = at + frame->object[i].offset;
    const uintptr_t hi = lo + frame->object[i].size;
    const uint64_t d = address < lo ? lo - address
                       : address >= hi ? address - hi + 1
                                       : 0;
    const int lives = isAlive(lo, frame->object[i].size);
    if (d < distance || (d == distance && lives && !alive))
      distance = d, nearest = (int)i, alive = lives;
  }
  report.local = nearest;
  putHex(&line, address);
  put(&line, " is ");
  if (nearest >= 0) {
    const struct __weavec_rt_frame_object *local = &frame->object[nearest];
    const uintptr_t lo = at + local->offset;
    putPlace(&line, address, lo, lo + local->size);
    put(&line, "'");
    put(&line, (const char *)local + local->name);
    put(&line, "' (");
    putUnsigned(&line, local->size, 10);
    put(&line, " bytes at offset ");
    putUnsigned(&line, local->offset, 10);
    put(&line, ")");
    if (strcmp(report.kind, "stack-use-after-scope") == 0)
      put(&line, ", whose scope has ended,");
  } else {
    put(&line, "in a frame");
  }
  put(&line, strcmp(report.kind, "stack-use-after-return") == 0
                 ? " in a frame of "
                 : " in the frame of ");
  put(&line, "\x01"); /* (the function's name, demangled when written) */
  if (strcmp(report.kind, "stack-use-after-return") == 0)
    put(&line, " that returned");
  if (own) {
    put(&line, " (thread ");
    putThread(&line, weavecRtThread());
    put(&line, ")");
  }
  put(&line, frame->objects != 0 ? ", whose locals are:" : "");
  *line.at = 0;
  return 1;
}

/* RFC 0040 section 5.4. */
static int describeGlobal(uintptr_t address) {
  const struct __weavec_rt_global *global = weavecRtGlobalAt(address);
  struct Line line = {report.object, report.object + sizeof report.object - 1};
  if (global == NULL)
    return 0;
  report.memory = GlobalMemory;
  report.global = global;
  putHex(&line, address);
  put(&line, " is ");
  putPlace(&line, address, global->address, global->address + global->size);
  put(&line, "the ");
  putUnsigned(&line, global->size, 10);
  put(&line, "-byte global '");
  putFunction(&line, global->name != 0 ? (const char *)global + global->name
                                        : "?");
  put(&line, "'");
  if (global->location != 0) {
    put(&line, " defined at ");
    put(&line, (const char *)global + global->location);
  }
  *line.at = 0;
  return 1;
}

/* Whether every byte of the frame object of `size` bytes at `base` is
 * addressable: whole granules, and a last one that holds its tail. */
static int frameObjectInScope(uintptr_t base, uint64_t size) {
  uintptr_t at;
  for (at = base; at < base + size; at += 16) {
    const unsigned char value = *weavecRtShadowOf(at);
    if (weavecRtShadowPoison(value))
      return 0;
    if (!weavecRtShadowFull(value) &&
        base + size - at > weavecRtShadowBytes(value))
      return 0;
  }
  return 1;
}

/* RFC 0056 section 3: the local of a guarded frame of this thread that
 * holds `address` or ends there, found as describeFrame finds it. */
int weavecRtFrameLocalAt(uintptr_t address, uintptr_t *base, uint64_t *size) {
  /* (A live frame starts above the stack pointer: the walk down ends
   * there.) */
  const uintptr_t bottom = (uintptr_t)__builtin_frame_address(0);
  const uintptr_t top = weavecRtStackTop();
  uintptr_t at = address & ~(uintptr_t)31;
  const struct __weavec_rt_frame *frame = NULL;
  unsigned steps;
  uint32_t i;
  if (top == 0 || address < bottom || address >= top ||
      !weavecRtShadowReady() || !weavecRtInWindow(address))
    return 0;
  for (steps = 0; steps < 32768 && at >= bottom; ++steps, at -= 32) {
    unsigned char value;
    const uintptr_t *words = (const uintptr_t *)at;
    /* A plain frame's shadow says nothing: eight of its bytes at once (the
     * 128 bytes that end with this boundary's 32). */
    if ((at & 127) == 96 && at - 96 >= bottom) {
      uint64_t chunk;
      memcpy(&chunk, weavecRtShadowOf(at - 96), sizeof chunk);
      if (chunk == 0) {
        at -= 96;
        steps += 3;
        continue;
      }
    }
    value = *weavecRtShadowOf(at);
    /* (A frame that returned holds no object.) */
    if (value == WeavecRtShadowReturned)
      return 0;
    if (value != WeavecRtShadowStackLeft || words[0] != WeavecRtFrameMagic)
      continue;
    at = frameBase(at, bottom);
    frame = (const struct __weavec_rt_frame *)((const uintptr_t *)at)[1];
    if (!weavecRtFrameKnown(frame) || address >= at + frame->reserved + 64)
      return 0;
    break;
  }
  if (frame == NULL)
    return 0;
  {
    /* Locals whose lifetimes never overlap share bytes (RFC 0036 section 2),
     * so more than one may hold the address: the one in scope, which is the
     * largest whose bytes are all addressable (one out of scope that is
     * larger reaches into a scope's poison or a redzone, and one that is
     * smaller lies inside it). With none in scope, the first. */
    unsigned count = 0;
    int live = 0;
    for (i = 0; i < frame->objects; ++i) {
      const uintptr_t lo = at + frame->object[i].offset;
      if (address < lo || address - lo > frame->object[i].size)
        continue;
      if (count++ == 0) {
        *base = lo;
        *size = frame->object[i].size;
      }
    }
    if (count <= 1)
      return count != 0;
    for (i = 0; i < frame->objects; ++i) {
      const uintptr_t lo = at + frame->object[i].offset;
      const uint64_t extent = frame->object[i].size;
      if (address < lo || address - lo > extent || (live && extent <= *size) ||
          !frameObjectInScope(lo, extent))
        continue;
      *base = lo;
      *size = extent;
      live = 1;
    }
    return 1;
  }
}

/* RFC 0056 section 3.1: an object a unit defines with no redzone, or what
 * the program mapped (amendment 43). */
static int describeExtent(uintptr_t address) {
  struct Line line = {report.object, report.object + sizeof report.object - 1};
  uintptr_t base = 0;
  uint64_t size = 0;
  const struct __weavec_rt_global *global = NULL;
  const int defined = weavecRtDefinedAt(address, &base, &size, &global);
  if (global != NULL ||
      (!defined && !weavecRtMappingAt(address, &base, &size)))
    return 0;
  report.memory = Destination;
  report.lo = base;
  report.hi = base + size;
  putHex(&line, address);
  put(&line, " is ");
  putPlace(&line, address, base, base + size);
  put(&line, "the ");
  putUnsigned(&line, size, 10);
  put(&line, defined ? "-byte object at " : "-byte mapping at ");
  putHex(&line, base);
  if (defined)
    put(&line, " (a constant of the program, or one of its arguments or its "
               "environment)");
  *line.at = 0;
  return 1;
}

/* The object paragraph of `address`, by what memory it is. */
static void describe(uintptr_t address) {
  if (strncmp(report.kind, "stack-", 6) == 0 &&
      strcmp(report.kind, "dynamic-stack-buffer-overflow") != 0) {
    /* (A frame that returned is overwritten by the report's own frames
     * unless it was deep below.) */
    if (!describeFrame(address) &&
        strcmp(report.kind, "stack-use-after-return") == 0) {
      struct Line line = {report.note, report.note + sizeof report.note - 1};
      putHex(&line, address);
      put(&line, " is in a frame that returned");
      *line.at = 0;
    }
    return;
  }
  if (strncmp(report.kind, "global-", 7) == 0) {
    (void)describeGlobal(address);
    return;
  }
  if (!describeHeap(address) && !describeGlobal(address))
    (void)describeFrame(address);
}

/*===-- Writing -------------------------------------------------------------===*/

static void putLocation(struct Line *line, int summary) {
  if (report.pc != 0 && !summary) {
    put(line, "pc ");
    putHex(line, report.pc);
    return;
  }
  if (report.file == NULL) {
    put(line, "<unknown>");
    return;
  }
  put(line, report.file);
  putNumber(line, ":", report.line);
  if (report.column != 0) {
    putNumber(line, ":", report.column);
  }
}

static void putFrameLocals(struct Line *line) {
  const struct __weavec_rt_frame *frame = report.frame;
  uint32_t i;
  for (i = 0; i < frame->objects && i < 32; ++i) {
    const struct __weavec_rt_frame_object *local = &frame->object[i];
    putNumber(line, "    [", local->offset);
    putNumber(line, ", ", (uint64_t)local->offset + local->size);
    put(line, ") '");
    put(line, (const char *)local + local->name);
    put(line, "'\n");
  }
}

static void writeText(struct Line *line) {
  const struct weavecRtSymbol *first = innermost(&report.stack);
  const char *at;
  put(line, "weavec: ");
  if (report.proven)
    put(line, "weavec.proven: ");
  put(line, report.kind);
  put(line, " at ");
  putLocation(line, 0);
  put(line, ": ");
  put(line, report.what);
  put(line, "\n");
  putStack(line, &report.stack);
  if (report.note[0] != 0) {
    put(line, "weavec: ");
    put(line, report.note);
    put(line, "\n");
  }
  if (report.found[0] != 0) {
    put(line, "weavec: ");
    put(line, report.found);
    put(line, "\n");
  }
  if (report.memory != NoMemory) {
    put(line, "weavec: ");
    if (report.foundIn)
      put(line, "the bounds were found: ");
    for (at = report.object; *at != 0; ++at)
      if (*at == '\x01')
        putFunction(line, (const char *)report.frame + report.frame->function);
      else if (line->at < line->end)
        *line->at++ = *at;
    put(line, "\n");
  }
  if (report.memory == HeapMemory) {
    putStack(line, report.heap.live ? &report.allocated : &report.released);
    if (!report.heap.live && !report.heap.mapping) {
      put(line, "weavec: the block was allocated");
      if (report.allocated.count != 0) {
        put(line, " by thread ");
        putThread(line, report.allocated.thread);
        put(line, ":\n");
        putStack(line, &report.allocated);
      } else {
        put(line, noStack());
        put(line, "\n");
      }
    }
    /* RFC 0045 section 9: a fast program reuses blocks at once. */
    if (weavecRtFastProgram)
      put(line, "weavec: note: built for speed; rebuild with "
                "-fweavec-safe-checks=full for exact use-after-free "
                "reports\n");
  } else if (report.memory == StackMemory) {
    putFrameLocals(line);
  }
  /* RFC 0057: what the callee was promised to do, and where. */
  if (report.contract != NULL) {
    const char *file = weavecRtSiteFile(report.contract);
    put(line, "weavec: the contract is declared at ");
    put(line, file != NULL ? file : "<unknown>");
    putNumber(line, ":", report.contract->line);
    if (report.contract->column != 0)
      putNumber(line, ":", report.contract->column);
    put(line, "\n");
  } else if (report.foreign) {
    put(line, "weavec: the contract is a row of the library table\n");
  }
  put(line, "weavec: summary: ");
  put(line, report.kind);
  put(line, " at ");
  putLocation(line, 1);
  if (first != NULL && first->function != NULL) {
    put(line, " in ");
    putFunction(line, first->function);
  }
  put(line, " (thread ");
  putThread(line, weavecRtThread());
  put(line, ")\n");
}

static void writeJson(struct Line *line) {
  putNumber(line, "{\"weavec\":", WEAVEC_RT_ABI);
  put(line, ",\"kind\":");
  putJson(line, report.kind);
  put(line, report.proven ? ",\"proven\":true" : ",\"proven\":false");
  put(line, ",\"site\":{\"file\":");
  putJson(line, report.file);
  putNumber(line, ",\"line\":", report.line);
  putNumber(line, ",\"column\":", report.column);
  put(line, "},\"what\":");
  putJson(line, report.what);
  if (report.op != NULL) {
    put(line, ",\"access\":{\"op\":");
    putJson(line, report.op);
    putNumber(line, ",\"width\":", report.width);
    putJsonHex(line, ",\"address\":", report.address);
    put(line, "}");
  }
  if (report.message != NULL) {
    put(line, ",\"message\":");
    putJson(line, report.message);
  }
  putNumber(line, ",\"thread\":{\"id\":", weavecRtThread());
  put(line, "},\"stack\":");
  putJsonStack(line, &report.stack);
  /* RFC 0056 section 5: a found bound and where it came from. */
  if (report.foundFrom != NotFound) {
    putJsonHex(line, ",\"bounds\":{\"low\":", report.foundLo);
    putJsonHex(line, ",\"high\":", report.foundHi);
    put(line, ",\"found\":");
    putJson(line, report.foundFrom == FoundRecord     ? "record"
                  : report.foundFrom == FoundReleased ? "released"
                                                      : "no-record");
    put(line, ",\"declaration\":");
    putJson(line, report.foundDeclaration);
    put(line, "}");
  }
  /* RFC 0057: the contract of the call at the site. */
  if (report.contract != NULL) {
    put(line, ",\"contract\":{\"file\":");
    putJson(line, weavecRtSiteFile(report.contract));
    putNumber(line, ",\"line\":", report.contract->line);
    putNumber(line, ",\"column\":", report.contract->column);
    put(line, "}");
  } else if (report.foreign) {
    put(line, ",\"contract\":\"table\"");
  }
  /* RFC 0065. */
  if (report.leak != NULL) {
    putNumber(line, ",\"leak\":{\"blocks\":", report.leak->blocks);
    putNumber(line, ",\"bytes\":", report.leak->bytes);
    putNumber(line, ",\"below\":", report.leak->below);
    putNumber(line, ",\"belowBytes\":", report.leak->belowBytes);
    if (report.leak->type != 0) {
      put(line, ",\"type\":");
      putJson(line, weavecRtLayoutName(weavecRtTypeLayout(report.leak->type)));
    }
    put(line, "}");
  }
  if (report.memory == HeapMemory) {
    putJsonHex(line, ",\"object\":{\"memory\":\"heap\",\"base\":", report.heap.base);
    putNumber(line, ",\"size\":", report.heap.size);
    /* RFC 0054 section 1.2: the type its allocation or a conversion gave it. */
    if (report.heap.type != 0) {
      put(line, ",\"type\":");
      putJson(line, weavecRtLayoutName(weavecRtTypeLayout(report.heap.type)));
    }
    put(line, report.heap.live ? ",\"state\":\"live\"" : ",\"state\":\"released\"");
    put(line, ",\"released\":");
    if (!report.heap.live && report.released.count != 0)
      putJsonStack(line, &report.released);
    else
      put(line, "null");
    put(line, ",\"allocated\":");
    if (report.allocated.count != 0)
      putJsonStack(line, &report.allocated);
    else
      put(line, "null");
    put(line, "}");
  } else if (report.memory == StackMemory) {
    const struct __weavec_rt_frame *frame = report.frame;
    char name[512];
    struct Line function = {name, name + sizeof name - 1};
    uint32_t i;
    putFunction(&function, (const char *)frame + frame->function);
    *function.at = 0;
    put(line, ",\"object\":{\"memory\":\"stack\",\"function\":");
    putJson(line, name);
    put(line, ",\"name\":");
    putJson(line, report.local >= 0
                      ? (const char *)&frame->object[report.local] +
                            frame->object[report.local].name
                      : NULL);
    put(line, ",\"locals\":[");
    for (i = 0; i < frame->objects; ++i) {
      put(line, i != 0 ? ",{\"name\":" : "{\"name\":");
      putJson(line, (const char *)&frame->object[i] + frame->object[i].name);
      putNumber(line, ",\"offset\":", frame->object[i].offset);
      putNumber(line, ",\"size\":", frame->object[i].size);
      put(line, "}");
    }
    put(line, "]}");
  } else if (report.memory == GlobalMemory) {
    const struct __weavec_rt_global *global = report.global;
    put(line, ",\"object\":{\"memory\":\"global\",\"name\":");
    putJson(line, global->name != 0 ? (const char *)global + global->name
                                    : NULL);
    put(line, ",\"location\":");
    putJson(line, global->location != 0
                      ? (const char *)global + global->location
                      : NULL);
    putJsonHex(line, ",\"base\":", global->address);
    putNumber(line, ",\"size\":", global->size);
    put(line, "}");
  } else if (report.memory == Destination) {
    putJsonHex(line, ",\"object\":{\"memory\":\"destination\",\"base\":", report.lo);
    putNumber(line, ",\"size\":", report.hi - report.lo);
    put(line, "}");
  }
  put(line, "}\n");
}

/* Starts a report: false when one is being written by this thread (a
 * failure inside a report). */
static int begin(const char *kind, const struct __weavec_rt_site *site) {
  const int self = (int)weavecRtThread();
  if (__atomic_load_n(&reportOwner, __ATOMIC_RELAXED) == self)
    return 0;
  weavecRtLock(&reportLock);
  __atomic_store_n(&reportOwner, self, __ATOMIC_RELAXED);
  memset(&report, 0, sizeof report);
  report.kind = kind;
  report.local = -1;
  if (site != NULL) {
    /* RFC 0045 section 10: a believed access through a null pointer (a
     * zeroed object's) faults in the fast build too; it is no hole. */
    report.proven = (site->flags & WeavecRtSiteProven) != 0 &&
                    !((site->flags & WeavecRtSiteBelieved) != 0 &&
                      strcmp(kind, "null-dereference") == 0);
    report.writes = (site->flags & WeavecRtSiteWrite) != 0;
    report.file = weavecRtSiteFile(site);
    report.line = site->line;
    report.column = site->column;
    if ((site->flags & WeavecRtSiteContract) != 0)
      report.contract = site + 1;
  }
  return 1;
}

/* Symbolizes every stack of the report, writes it and ends it. */
static void finish(void) {
  uintptr_t pcs[3 * WeavecRtReportFrames];
  unsigned count = 0;
  struct Stack *const stacks[3] = {&report.stack, &report.released,
                                   &report.allocated};
  unsigned i;
  struct Line line = {reportText, reportText + sizeof reportText - 2};
  for (i = 0; i < 3; ++i) {
    stacks[i]->first = count;
    memcpy(&pcs[count], stacks[i]->pc, stacks[i]->count * sizeof(uintptr_t));
    count += stacks[i]->count;
  }
  weavecRtSymbolize(pcs, count, symbols);
  /* RFC 0051: the first frame with a location. */
  for (i = 0; report.locate && report.file == NULL && i < report.stack.count;
       ++i) {
    const struct weavecRtSymbol *at = &symbols[report.stack.first + i].lines[0];
    if (symbols[report.stack.first + i].count != 0 && at->file != NULL) {
      report.file = at->file;
      report.line = at->line;
      report.column = at->column;
      report.pc = 0;
    }
  }
  /* A location the site does not give: the first frame's. */
  if (report.file == NULL && innermost(&report.stack) != NULL &&
      innermost(&report.stack)->file != NULL) {
    report.file = innermost(&report.stack)->file;
    report.line = innermost(&report.stack)->line;
    report.column = innermost(&report.stack)->column;
  }
  if (jsonSetting)
    writeJson(&line);
  else
    writeText(&line);
  /* (A report cut at the buffer's end still ends its line.) */
  if (line.at == line.end)
    *line.at++ = '\n';
  emit(reportText, (size_t)(line.at - reportText));
  __atomic_store_n(&reportOwner, -1, __ATOMIC_RELAXED);
  weavecRtUnlock(&reportLock);
}

/* The access's stack: the program's frames from its call into the
 * runtime. */
static __attribute__((noinline)) void captureAccess(void) {
  report.stack.count =
      weavecRtUnwind(report.stack.pc, WeavecRtReportFrames,
                     (uintptr_t)__builtin_frame_address(0), 0);
  report.stack.thread = weavecRtThread();
}

/* The first line's `<what>` of an access. */
static void accessWhat(uintptr_t address, uint64_t width) {
  struct Line line = {report.what, report.what + sizeof report.what - 1};
  report.address = address;
  report.width = width;
  if (strcmp(report.kind, "index-out-of-bounds") == 0) {
    put(&line, "index ");
    if ((long long)address < 0) {
      put(&line, "-");
      putUnsigned(&line, 0 - (unsigned long long)address, 10);
    } else {
      putUnsigned(&line, address, 10);
    }
    report.op = NULL;
  } else if (strcmp(report.kind, "bounds-conversion") == 0) {
    /* RFC 0042 section 6: what the pointer's destination needs; nothing, of
     * a position, which only stays with its object (RFC 0056 amendment
     * 49). */
    if (width == 0) {
      putHex(&line, address);
      put(&line, " is outside the object it was made from");
    } else {
      put(&line, "needs ");
      putUnsigned(&line, width, 10);
      put(&line, width == 1 ? " byte at " : " bytes at ");
      putHex(&line, address);
    }
    report.op = "convert";
  } else if (width == 0) {
    put(&line, "access at ");
    putHex(&line, address);
    report.op = "access";
  } else {
    report.op = report.writes ? "write" : "read";
    put(&line, report.op);
    put(&line, " of ");
    putUnsigned(&line, width, 10);
    put(&line, " bytes at ");
    putHex(&line, address);
  }
  *line.at = 0;
}

/* Whether report mode reported the site already (or should not stop). */
static int reportsOnce(const struct __weavec_rt_site *site) {
  return site != NULL && (site->flags & WeavecRtSiteReport) != 0 &&
         !abortSetting;
}

static int seenSite(const char *kind, const struct __weavec_rt_site *site) {
  unsigned long long hash = hashText(14695981039346656037ULL, kind);
  hash = hashText(hash, weavecRtSiteFile(site));
  hash = (hash ^ site->line) * 1099511628211ULL;
  hash = (hash ^ site->column) * 1099511628211ULL;
  return !firstReport(hash);
}

static void stop(const struct __weavec_rt_site *site) {
  if (!reportsOnce(site))
    trapNow();
}

/*===-- Failures ------------------------------------------------------------===*/

/* RFC 0039 section 6: the C++ library's code after a failed check is
 * unreachable, so the report stops the program in every mode. */
void weavecRtFailMessage(const char *kind, const char *message,
                         const struct __weavec_rt_site *site) {
  if (begin(kind, site)) {
    struct Line line = {report.what, report.what + sizeof report.what - 1};
    put(&line, message);
    *line.at = 0;
    report.message = message;
    captureAccess();
    finish();
  }
  trapNow();
}

void weavecRtFailTyped(const char *kind, const char *message,
                       uintptr_t address, const struct __weavec_rt_site *site) {
  if (reportsOnce(site) && seenSite(kind, site))
    return;
  if (begin(kind, site)) {
    struct Line line = {report.what, report.what + sizeof report.what - 1};
    put(&line, message);
    *line.at = 0;
    report.message = message;
    captureAccess();
    if (address != 0)
      describe(address);
    finish();
  }
  stop(site);
}

/* A report whose object paragraph is `address`'s, or the one
 * `paragraph` writes. */
static void fail(const char *kind, uintptr_t address, uint64_t width,
                 const struct __weavec_rt_site *site, int object) {
  if (reportsOnce(site) && seenSite(kind, site))
    return;
  if (begin(kind, site)) {
    accessWhat(address, width);
    captureAccess();
    if (object)
      describe(address);
    finish();
  }
}

void weavecRtFail(const char *kind, uintptr_t address, uint64_t width,
                  const struct __weavec_rt_site *site) {
  fail(kind, address, width, site,
       strcmp(kind, "null-dereference") != 0 &&
           strcmp(kind, "index-out-of-bounds") != 0 &&
           strcmp(kind, "overlapping-copy") != 0);
  stop(site);
}

/* RFC 0058 section 8: the monitor's finding, at the site of the release
 * that found no mark; it is always weavec.proven, and the program goes on
 * (the block waited for the sweep that found it). */
void weavecRtFailUnmarked(uintptr_t target, size_t size, const char *type,
                          uintptr_t holder, const char *holderType,
                          uint64_t offset,
                          const struct __weavec_rt_site *site) {
  if (begin("unmarked-reference", site)) {
    struct Line line = {report.what, report.what + sizeof report.what - 1};
    report.proven = 1;
    report.address = target;
    report.width = 0;
    put(&line, "the ");
    putUnsigned(&line, size, 10);
    put(&line, "-byte heap block of type '");
    put(&line, type);
    put(&line, "' at ");
    putHex(&line, target);
    put(&line, " has no mark and offset ");
    putUnsigned(&line, offset, 10);
    put(&line, " of a '");
    put(&line, holderType);
    put(&line, "' at ");
    putHex(&line, holder - offset);
    put(&line, " points to it");
    *line.at = 0;
    finish();
  }
}

/* RFC 0056 amendment 49: an end that was given to what is believed to point
 * to an object: what to declare. */
static void putEndHint(struct Line *line, uintptr_t address, uint64_t width,
                       uintptr_t hi) {
  if (address == hi && width != 0 &&
      strcmp(report.kind, "bounds-conversion") == 0)
    put(line, "; if it is meant as an end, declare it 'WEAVEC_COUNTED_BY(0)', "
              "or 'WEAVEC_ENDED_BY(end)' the pointer that moves to it");
}

/* RFC 0036 section 6: the destination [lo, hi) of a fortified call;
 * RFC 0041 section 4: a safe function's pointer's bounds. */
void weavecRtFailObject(const char *kind, const char *what, uintptr_t address,
                        uint64_t width, uintptr_t lo, uintptr_t hi,
                        const struct __weavec_rt_site *site) {
  if (reportsOnce(site) && seenSite(kind, site))
    return;
  if (begin(kind, site)) {
    struct Line line = {report.object, report.object + sizeof report.object - 1};
    accessWhat(address, width);
    captureAccess();
    report.memory = Destination;
    report.lo = lo;
    report.hi = hi;
    putHex(&line, address);
    put(&line, " is ");
    putPlace(&line, address, lo, hi);
    put(&line, "the ");
    putUnsigned(&line, hi - lo, 10);
    put(&line, "-byte ");
    put(&line, what);
    put(&line, " at ");
    putHex(&line, lo);
    putEndHint(&line, address, width, hi);
    *line.at = 0;
    finish();
  }
  stop(site);
}

/* RFC 0056 section 5: an access outside a found bound [lo, hi), or a
 * conversion it does not cover. After the line every bound's report has,
 * the report says where the bound came from: the paragraph of the object
 * the records gave, that its block was released, or that the memory has no
 * record and which declaration to bound. */
void weavecRtFailFound(uintptr_t address, uint64_t width, uintptr_t lo,
                       uintptr_t hi, const struct __weavec_rt_site *site,
                       const struct __weavec_rt_question *question) {
  const char *kind = site != NULL && (site->flags & WeavecRtSiteConvert) != 0
                         ? "bounds-conversion"
                         : "pointer-out-of-bounds";
  /* (RFC 0056 amendment 74: a pointer that is only copied may be to a block
   * that was released: it reaches that block's bytes alone, RFC 0058.) */
  if (site != NULL && (site->flags & WeavecRtSiteBelieved) != 0 &&
      weavecRtBoundRecord(address) == 2)
    return;
  if (reportsOnce(site) && seenSite(kind, site))
    return;
  if (begin(kind, site)) {
    struct Line note = {report.note, report.note + sizeof report.note - 1};
    struct Line found = {report.found, report.found + sizeof report.found - 1};
    const int record = weavecRtBoundRecord(lo);
    const char *declaration =
        question != NULL && question->declaration != 0
            ? (const char *)&question->declaration + question->declaration
            : NULL;
    report.foundFrom =
        record == 0 ? FoundNothing : record == 2 ? FoundReleased : FoundRecord;
    report.foundLo = lo;
    report.foundHi = hi;
    report.foundDeclaration = declaration;
    accessWhat(address, width);
    captureAccess();
    putHex(&note, address);
    put(&note, " is ");
    putPlace(&note, address, lo, hi);
    put(&note, "the ");
    putUnsigned(&note, hi - lo, 10);
    put(&note, "-byte bounds of the pointer at ");
    putHex(&note, lo);
    putEndHint(&note, address, width, hi);
    *note.at = 0;
    if (record == 0) {
      put(&found, "the pointer has no declared bound and ");
      putHex(&found, lo);
      put(&found, " has no record (memory WeaveC did not allocate or "
                  "define): one object, or one string; declare the bound of '");
      put(&found, declaration != NULL ? declaration : "the pointer");
      put(&found, "'");
    } else {
      if (!describeHeap(lo) && !describeGlobal(lo) && !describeExtent(lo))
        (void)describeFrame(lo);
      if (record == 2) {
        put(&found, "the bounds were found: the block was released");
      } else if (report.memory == NoMemory) {
        put(&found, "the bounds were found: ");
        putHex(&found, lo);
        put(&found, " is in a local its function recorded for its scope");
      } else {
        report.foundIn = 1;
      }
    }
    *found.at = 0;
    finish();
  }
  stop(site);
}

/* RFC 0057 section 8: a foreign function wrote past what its contract
 * gives an argument; the paragraph is the object the bytes are in. */
void weavecRtFailForeign(const char *function, uint64_t bytes,
                         uint32_t argument, uintptr_t address,
                         const struct __weavec_rt_site *site) {
  static const char kind[] = "foreign-overflow";
  if (reportsOnce(site) && seenSite(kind, site))
    return;
  if (begin(kind, site)) {
    struct Line line = {report.what, report.what + sizeof report.what - 1};
    report.foreign = 1;
    report.address = address;
    report.width = bytes;
    report.op = "write";
    put(&line, "'");
    putFunction(&line, function != NULL ? function : "?");
    put(&line, "' wrote past the ");
    putUnsigned(&line, bytes, 10);
    put(&line, bytes == 1 ? " byte" : " bytes");
    put(&line, " its contract gives argument ");
    putUnsigned(&line, argument, 10);
    put(&line, ", at ");
    putHex(&line, address);
    *line.at = 0;
    captureAccess();
    if (!describeHeap(address) && !describeGlobal(address))
      (void)describeFrame(address);
    finish();
  }
  stop(site);
}

/* RFC 0037 section 8.3: a color mismatch names the root the access was
 * computed from, and the object the access landed in. */
void weavecRtFailJump(const char *kind, uintptr_t address, uint64_t width,
                      uintptr_t root, const struct __weavec_rt_site *site) {
  if (reportsOnce(site) && seenSite(kind, site))
    return;
  if (begin(kind, site)) {
    struct Line line = {report.note, report.note + sizeof report.note - 1};
    accessWhat(address, width);
    putHex(&line, address);
    put(&line, " is ");
    putUnsigned(&line, address >= root ? address - root : root - address, 10);
    put(&line, address >= root ? " bytes after its base "
                               : " bytes before its base ");
    putHex(&line, root);
    put(&line, ", in another object");
    *line.at = 0;
    captureAccess();
    describe(address);
    finish();
  }
  stop(site);
}

static const char *formName(unsigned form) {
  return form == WeavecRtFormNew        ? "operator new"
         : form == WeavecRtFormNewArray ? "operator new[]"
                                        : "malloc";
}

const char *weavecRtReleaseName(unsigned form) {
  return form == WeavecRtFormNew        ? "operator delete"
         : form == WeavecRtFormNewArray ? "operator delete[]"
                                        : "free";
}

/* RFC 0040 section 5.5. */
void weavecRtFailRelease(const struct weavecRtRelease *bad) {
  static const char *const Kinds[4] = {"double-free", "invalid-free",
                                       "alloc-release-mismatch",
                                       "release-while-shared"};
  if (begin(Kinds[bad->kind], bad->site)) {
    struct Line line = {report.what, report.what + sizeof report.what - 1};
    const uintptr_t address = (uintptr_t)bad->p;
    report.op = bad->by;
    report.address = address;
    captureAccess();
    (void)describeHeap(address);
    put(&line, bad->by);
    put(&line, " of ");
    putHex(&line, address);
    if (bad->kind == WeavecRtInvalidFree) {
      put(&line, ": ");
      if (bad->why != NULL) {
        put(&line, bad->why);
      } else {
        put(&line, "inside the ");
        putUnsigned(&line, report.heap.size, 10);
        put(&line, "-byte heap block at ");
        putHex(&line, report.heap.base);
      }
      if (report.memory == NoMemory && !describeGlobal(address))
        (void)describeFrame(address);
    } else if (bad->kind == WeavecRtShared) {
      put(&line, ": a thread that was started with it still runs");
    } else if (bad->kind == WeavecRtMismatch) {
      if (bad->size == SIZE_MAX) {
        put(&line, ": allocated by ");
        put(&line, formName(bad->allocatedBy));
      } else {
        put(&line, ": size ");
        putUnsigned(&line, bad->size, 10);
        put(&line, " for a ");
        putUnsigned(&line, report.heap.size, 10);
        put(&line, "-byte block");
      }
    }
    *line.at = 0;
    finish();
  }
  /* The allocator cannot go on from a bad release. */
  trapNow();
}

void weavecRtDie(const char *message) {
  static const char Prefix[] = "weavec: error: ";
  char text[512];
  struct Line line = {text, text + sizeof text - 2};
  put(&line, Prefix);
  put(&line, message);
  *line.at++ = '\n';
  emit(text, (size_t)(line.at - text));
  trapNow();
}

/*===-- Faults (RFC 0037 section 6) ----------------------------------------===*/

#if defined(__linux__) && defined(__aarch64__)
/* Whether the fault wrote, by its syndrome: a record of the extensions that
 * the kernel puts after the registers, each with its magic number and its
 * size, up to one of size zero. (Read by its bytes: the C libraries' headers
 * name the records differently, and musl's names none.) */
static int faultWrote(const ucontext_t *uc) {
  const unsigned char *at = (const unsigned char *)uc->uc_mcontext.__reserved;
  const unsigned char *end = at + 4096;
  while (end - at >= 16) {
    uint32_t record[2]; /* the magic number and the size */
    memcpy(record, at, sizeof record);
    if (record[0] == 0x45535201U) { /* ESR_MAGIC */
      uint64_t syndrome;
      memcpy(&syndrome, at + sizeof record, sizeof syndrome);
      /* Bit 6 (WnR) of a data abort from a program: set by a write. */
      return ((syndrome >> 26) & 0x3F) == 0x24 ? (int)((syndrome >> 6) & 1)
                                               : -1;
    }
    if (record[1] < sizeof record || record[1] > (size_t)(end - at))
      break;
    at += record[1];
  }
  return -1;
}
#endif

/* The faulting instruction's address and, where the context says, whether
 * it wrote (1), read (0) or is unknown (-1). */
static uintptr_t faultPc(const void *context, int *write) {
  const ucontext_t *uc = (const ucontext_t *)context;
  *write = -1;
#if defined(__APPLE__) && defined(__aarch64__)
  /* A data abort's syndrome: bit 6 (WnR) is set by a write. */
  *write = (uc->uc_mcontext->__es.__esr >> 6) & 1;
  return (uintptr_t)arm_thread_state64_get_pc(uc->uc_mcontext->__ss);
#elif defined(__APPLE__) && defined(__x86_64__)
  *write = (uc->uc_mcontext->__es.__err & 2) != 0;
  return (uintptr_t)uc->uc_mcontext->__ss.__rip;
#elif defined(__linux__) && defined(__x86_64__)
  *write = (uc->uc_mcontext.gregs[REG_ERR] & 2) != 0;
  return (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
#elif defined(__linux__) && defined(__aarch64__)
  *write = faultWrote(uc);
  return (uintptr_t)uc->uc_mcontext.pc;
#else
  (void)uc;
  return 0;
#endif
}

/* RFC 0038 section 4: the default disposition, set here rather than left to
 * SA_RESETHAND, which a program that saved and restored this handler has
 * dropped (Python's faulthandler): raising the signal again under this
 * handler would never end. */
static void raiseDefault(int signal) {
  struct sigaction action;
  memset(&action, 0, sizeof action);
  action.sa_handler = SIG_DFL;
  sigemptyset(&action.sa_mask);
  (void)sigaction(signal, &action, NULL);
  (void)raise(signal);
}

/* The frame pointer of the interrupted code. */
static uintptr_t faultFp(const void *context) {
  const ucontext_t *uc = (const ucontext_t *)context;
#if defined(__APPLE__) && defined(__aarch64__)
  return (uintptr_t)arm_thread_state64_get_fp(uc->uc_mcontext->__ss);
#elif defined(__APPLE__) && defined(__x86_64__)
  return (uintptr_t)uc->uc_mcontext->__ss.__rbp;
#elif defined(__linux__) && defined(__x86_64__)
  return (uintptr_t)uc->uc_mcontext.gregs[REG_RBP];
#elif defined(__linux__) && defined(__aarch64__)
  return (uintptr_t)uc->uc_mcontext.regs[29];
#else
  (void)uc;
  return 0;
#endif
}

/*===-- A full stack (RFC 0051 section 3.3) ---------------------------------===*/

/* A thread's alternate signal stack: the fault handler runs on it, so that a
 * fault on a full stack is reported. A mapping of its own, marked at its
 * base so that a thread's end gives back only the runtime's. */
enum { AltStackBytes = 256 * 1024 };
static const uint64_t AltStackMark = 0x77656176656373ULL; /* "weavecs" */

void *weavecRtMapKept(struct weavecRtKept *kept, size_t bytes) {
  void *map;
  unsigned i;
  for (i = 0; i < WeavecRtKept; ++i)
    if (__atomic_load_n(&kept->maps[i], __ATOMIC_RELAXED) != NULL) {
      map = __atomic_exchange_n(&kept->maps[i], NULL, __ATOMIC_ACQUIRE);
      if (map != NULL)
        return map;
    }
  map = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS,
             -1, 0);
  return map == MAP_FAILED ? NULL : map;
}

void weavecRtUnmapKept(struct weavecRtKept *kept, void *map, size_t bytes) {
  unsigned i;
  for (i = 0; i < WeavecRtKept; ++i) {
    void *none = NULL;
    if (__atomic_compare_exchange_n(&kept->maps[i], &none, map, 0,
                                    __ATOMIC_RELEASE, __ATOMIC_RELAXED))
      return;
  }
  (void)munmap(map, bytes);
}

static struct weavecRtKept keptAltStacks;

void weavecRtAltStack(void) {
  stack_t current;
  stack_t fresh;
  void *map;
  if (sigaltstack(NULL, &current) != 0 || (current.ss_flags & SS_DISABLE) == 0)
    return;
  map = weavecRtMapKept(&keptAltStacks, AltStackBytes);
  if (map == NULL)
    return;
  *(uint64_t *)map = AltStackMark;
  memset(&fresh, 0, sizeof fresh);
  fresh.ss_sp = map;
  fresh.ss_size = AltStackBytes;
  if (sigaltstack(&fresh, NULL) != 0)
    weavecRtUnmapKept(&keptAltStacks, map, AltStackBytes);
}

void weavecRtAltStackDrop(void) {
  stack_t current;
  stack_t off;
  if (sigaltstack(NULL, &current) != 0 ||
      (current.ss_flags & (SS_DISABLE | SS_ONSTACK)) != 0 ||
      current.ss_size != AltStackBytes || current.ss_sp == NULL ||
      *(const uint64_t *)current.ss_sp != AltStackMark)
    return;
  memset(&off, 0, sizeof off);
  off.ss_flags = SS_DISABLE;
  if (sigaltstack(&off, NULL) == 0)
    weavecRtUnmapKept(&keptAltStacks, current.ss_sp, AltStackBytes);
}

/* Every thread gets its alternate stack before its start routine runs: on
 * Darwin from the threads' introspection hook (and gives it back as it
 * ends), on Linux from the runtime's pthread_create, which wraps the start
 * routine. A thread the runtime does not see start (one a -static program's
 * C library creates) gets one with its first allocation. */
#if defined(__APPLE__)
static pthread_introspection_hook_t previousHook;

static void onThreadEvent(unsigned int event, pthread_t thread, void *address,
                          size_t size) {
  /* (The thread that starts it is told first.) */
  if (event == PTHREAD_INTROSPECTION_THREAD_CREATE) {
    (void)weavecRtGive((uintptr_t)thread);
    if (thread != pthread_self())
      weavecRtBegins((uintptr_t)thread);
  }
  if (thread == pthread_self()) {
    if (event == PTHREAD_INTROSPECTION_THREAD_START) {
      weavecRtAltStack();
      weavecRtGiven(weavecRtGivenTo((uintptr_t)thread));
    } else if (event == PTHREAD_INTROSPECTION_THREAD_TERMINATE) {
      weavecRtInherit(NULL);
      weavecRtGiveBack(weavecRtGivenTo((uintptr_t)thread));
      weavecRtEnds((uintptr_t)thread);
      weavecRtAltStackDrop();
    }
  }
  if (previousHook != NULL)
    previousHook(event, thread, address, size);
}

static void watchThreads(void) {
  previousHook = pthread_introspection_hook_install(onThreadEvent);
}
#else
struct weavecRtStart {
  void *(*routine)(void *);
  void *argument;
  unsigned given;
};

/* What threads are started with: in mappings, which a sweep reads, since the
 * argument may be all that refers to a block until the thread runs. */
static struct weavecRtKept keptStarts;

static void endThread(void *given) {
  weavecRtInherit(NULL);
  weavecRtGiveBack((unsigned)(uintptr_t)given);
  weavecRtEnds(0);
  weavecRtAltStackDrop();
}

static void *startThread(void *start) {
  struct weavecRtStart copy = *(struct weavecRtStart *)start;
  void *result;
  memset(start, 0, sizeof copy);
  weavecRtUnmapKept(&keptStarts, start, sizeof copy);
  weavecRtAltStack();
  weavecRtGiven(copy.given);
  pthread_cleanup_push(endThread, (void *)(uintptr_t)copy.given);
  result = copy.routine(copy.argument);
  pthread_cleanup_pop(1);
  return result;
}

typedef int (*weavecRtCreate)(pthread_t *, const pthread_attr_t *,
                              void *(*)(void *), void *);

/* `given`: the number of what the thread is given. */
static int createThread(pthread_t *thread, const pthread_attr_t *attributes,
                        void *(*routine)(void *), void *argument,
                        unsigned given) {
  static weavecRtCreate next;
  struct weavecRtStart *start;
  int status = EAGAIN;
  if (next == NULL)
    next = (weavecRtCreate)dlsym(RTLD_NEXT, "pthread_create");
  if (next == NULL)
    return status;
  start = (struct weavecRtStart *)weavecRtMapKept(&keptStarts, sizeof *start);
  if (start == NULL) {
    /* (Nothing would say when it ends.) */
    weavecRtGiveBack(given);
    __weavec_rt_lent(EAGAIN, 0);
    return next(thread, attributes, routine, argument);
  }
  start->routine = routine;
  start->argument = argument;
  start->given = given;
  weavecRtBegins(0);
  status = next(thread, attributes, startThread, start);
  if (status != 0) {
    weavecRtEnds(0);
    memset(start, 0, sizeof *start);
    weavecRtUnmapKept(&keptStarts, start, sizeof *start);
  }
  return status;
}

WEAVEC_RT_REPLACEABLE int pthread_create(pthread_t *thread,
                                         const pthread_attr_t *attributes,
                                         void *(*routine)(void *),
                                         void *argument) {
  return createThread(thread, attributes, routine, argument, weavecRtGive(0));
}

/* C11's threads are POSIX's here (thrd_t is pthread_t, and thrd_join gives
 * back as an int what the start routine returned); the C library's own
 * thrd_create does not call pthread_create by its name. */
struct weavecRtStart11 {
  int (*routine)(void *);
  void *argument;
};

static void *startThread11(void *argument) {
  struct weavecRtStart11 copy = *(struct weavecRtStart11 *)argument;
  (void)munmap(argument, sizeof copy);
  return (void *)(intptr_t)copy.routine(copy.argument);
}

WEAVEC_RT_REPLACEABLE int thrd_create(pthread_t *thread,
                                      int (*routine)(void *), void *argument) {
  enum { Success = 0, Failed = 2, NoMemory11 = 3 };
  struct weavecRtStart11 *start = (struct weavecRtStart11 *)mmap(
      NULL, sizeof *start, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS,
      -1, 0);
  int status;
  if ((void *)start == MAP_FAILED)
    return NoMemory11;
  start->routine = routine;
  start->argument = argument;
  status = createThread(thread, NULL, startThread11, start, weavecRtGive(0));
  if (status == 0)
    return Success;
  (void)munmap(start, sizeof *start);
  return status == ENOMEM || status == EAGAIN ? NoMemory11 : Failed;
}

static void watchThreads(void) {}
#endif

/* Whether a fault at `address` is in the guard below the calling thread's
 * stack, within the distance one probe of a frame can reach. */
static int belowStack(uintptr_t address, uintptr_t *size) {
  uintptr_t low = 0;
  uintptr_t high = 0;
  weavecRtOwnStack(&low, &high);
  *size = high - low;
  return low != 0 && address < low + 4096 && address + 256 * 1024 >= low;
}

/* A fault the shadow did not see (a wild access, the inaccessible middle of
 * a huge block): one report, with the stack from the faulting instruction
 * (RFC 0040 section 5.6), then the signal again under the default
 * disposition, which ends the program as it would have when the handler
 * returns (a signal sent, which no access would retry, too). */
static void onFault(int signal, siginfo_t *info, void *context) {
  const uintptr_t address = (uintptr_t)info->si_addr;
  int write = -1;
  const uintptr_t pc = faultPc(context, &write);
  /* A signal sent (kill, raise) faulted nothing: Linux says who sent it;
   * Darwin's arm64 syndrome says the thread was in a system call. */
#if defined(__APPLE__) && defined(__aarch64__)
  const int sent = ((((const ucontext_t *)context)->uc_mcontext->__es.__esr >>
                     26) & 0x3F) == 0x15;
#else
  const int sent = info->si_code <= 0;
#endif
  uintptr_t size = 0;
  if (!sent && belowStack(address, &size) && begin("stack-exhaustion", NULL)) {
    struct Line line = {report.what, report.what + sizeof report.what - 1};
    report.locate = 1;
    report.pc = pc;
    report.op = "access";
    report.address = address;
    report.stack.thread = weavecRtThread();
    put(&line, "thread T");
    putUnsigned(&line, report.stack.thread, 10);
    put(&line, "'s stack of ");
    putUnsigned(&line, size / 1024, 10);
    put(&line, " KiB is full");
    *line.at = 0;
    report.stack.count = weavecRtUnwind(report.stack.pc, WeavecRtReportFrames,
                                        faultFp(context), pc);
    finish();
  } else if (!sent && begin("memory-fault", NULL)) {
    struct Line line = {report.what, report.what + sizeof report.what - 1};
    report.pc = pc;
    report.op = write == 1 ? "write" : write == 0 ? "read" : "access";
    report.address = address;
    put(&line, report.op);
    put(&line, " at ");
    putHex(&line, address);
    *line.at = 0;
    report.stack.count = weavecRtUnwind(report.stack.pc, WeavecRtReportFrames,
                                        faultFp(context), pc);
    report.stack.thread = weavecRtThread();
    (void)describeHeap(address);
    finish();
  }
  raiseDefault(signal);
}

/* The handlers go where the disposition is the default, so that a program's
 * own handler (installed before or after) is its own. WEAVEC_RT_FAULTS=0
 * installs none. */
__attribute__((constructor)) static void watchFaults(void) {
  static const int Faults[2] = {SIGSEGV, SIGBUS};
  const char *value = getenv("WEAVEC_RT_FAULTS");
  int i;
  if (value != NULL && strcmp(value, "0") == 0)
    return;
  /* The main thread's alternate stack, and every other thread's. */
  weavecRtAltStack();
  watchThreads();
  for (i = 0; i < 2; ++i) {
    struct sigaction action;
    if (sigaction(Faults[i], NULL, &action) != 0 ||
        (action.sa_flags & SA_SIGINFO) != 0 || action.sa_handler != SIG_DFL)
      continue;
    memset(&action, 0, sizeof action);
    action.sa_sigaction = onFault;
    action.sa_flags = SA_SIGINFO | SA_RESETHAND | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    (void)sigaction(Faults[i], &action, NULL);
  }
}

/*===-- Leaks at exit (RFC 0065) --------------------------------------------===*/

static void putBlocks(struct Line *line, size_t blocks, size_t bytes) {
  putUnsigned(line, blocks, 10);
  put(line, blocks == 1 ? " block (" : " blocks (");
  putUnsigned(line, bytes, 10);
  put(line, bytes == 1 ? " byte)" : " bytes)");
}

void weavecRtReportLeaks(const struct weavecRtLeak *leaks, size_t count) {
  enum { MostLeaks = 50 };
  size_t blocks = 0;
  size_t bytes = 0;
  size_t i;
  for (i = 0; i < count; ++i) {
    const struct weavecRtLeak *leak = &leaks[i];
    blocks += leak->blocks + leak->below;
    bytes += leak->bytes + leak->belowBytes;
    if (i < MostLeaks && begin("leak", NULL)) {
      struct Line line = {report.what, report.what + sizeof report.what - 1};
      report.leak = leak;
      report.locate = 1;
      loadStack(&report.stack, leak->stack);
      putBlocks(&line, leak->blocks, leak->bytes);
      if (leak->type != 0) {
        put(&line, " of type '");
        put(&line, weavecRtLayoutName(weavecRtTypeLayout(leak->type)));
        put(&line, "'");
      }
      put(&line,
          leak->blocks == 1 ? " is never released" : " are never released");
      if (leak->below != 0) {
        put(&line, ", and ");
        putBlocks(&line, leak->below, leak->belowBytes);
        put(&line, leak->blocks == 1 ? " that only it points to"
                                     : " that only they point to");
      }
      if (report.stack.count == 0)
        put(&line, noStack());
      *line.at = 0;
      finish();
    }
  }
  if (!jsonSetting) {
    char text[200];
    struct Line line = {text, text + sizeof text - 2};
    put(&line, "weavec: ");
    putBlocks(&line, blocks, bytes);
    put(&line, " leaked, from ");
    putUnsigned(&line, count, 10);
    put(&line, count == 1 ? " place" : " places");
    if (count > MostLeaks)
      put(&line, " (the 50 largest are above)");
    put(&line, "\n");
    emit(text, (size_t)(line.at - text));
  }
}

void weavecRtLeaksExit(void) {
  (void)fflush(NULL);
  _exit(23);
}

static void checkLeaks(void *none) {
  int found;
  (void)none;
  if (!weavecRtLeaks)
    return;
  /* (What the program printed comes first.) */
  (void)fflush(NULL);
  found = weavecRtFindLeaks();
  if (found == 1)
    weavecRtLeaksExit();
  if (found < 0) {
    static const char text[] = "weavec: leaks were not checked: the program's "
                               "threads could not be stopped\n";
    emit(text, sizeof text - 1);
  }
}

extern int __cxa_atexit(void (*function)(void *), void *argument, void *image);

/* The first handler that the process registers is the last to run, after the
 * destructors of the program and its libraries. It belongs to no image, so
 * that the loader does not run it with this library's destructors, below a
 * frame of its own that leaves many old words of the stack as they are. */
void weavecRtReadyLeaks(void) {
  (void)__cxa_atexit(checkLeaks, NULL, NULL);
}

/*===-- Statistics ----------------------------------------------------------===*/

/* Counted without synchronization: a diagnostic aid, not an account. */
unsigned long long weavecRtStats[WeavecRtStatCount];
int weavecRtStatsOn;

/* Read once, in a constructor, as the other variables are. */
__attribute__((constructor)) static void readStats(void) {
  const char *value = getenv("WEAVEC_RT_STATS");
  weavecRtStatsOn = value != NULL && strcmp(value, "1") == 0;
}

static void statLine(struct Line *line, char *text) {
  long written;
  *line->at++ = '\n';
  written = (long)write(2, text, (size_t)(line->at - text));
  (void)written;
}

__attribute__((destructor)) static void printStats(void) {
  static const char *const Names[WeavecRtStatCount] = {
      "allocations", "releases",     "recycled slots", "huge blocks",
      "slow guards", "range guards", "string guards",  "stack unpoisons",
      "sweeps", "typed allocations", "releases to a pool",
      "pooled slots moved to the quarantine", "conversions checked",
      "conversions believed", "bounds found",
      "bounds found that the short path answers",
      "bounds found in memory with no record",
      "typed releases referenced (to the quarantine)",
      "typed releases that a caller's borrow may see (to the quarantine)"};
  char text[400];
  struct Line line = {text, text + sizeof text - 2};
  int i;
  if (!weavecRtStatsOn)
    return;
  for (i = 0; i < WeavecRtStatCount; ++i) {
    line.at = text;
    put(&line, "weavec: runtime: ");
    putUnsigned(&line, weavecRtStats[i], 10);
    put(&line, " ");
    put(&line, Names[i]);
    statLine(&line, text);
  }
  {
    /* RFC 0056 section 8: the twenty sites that asked most. */
    const struct __weavec_rt_question *shown[20];
    unsigned count = 0;
    unsigned n;
    for (n = 0; n < 20; ++n) {
      const struct __weavec_rt_question *best = NULL;
      const struct __weavec_rt_question *each;
      unsigned k;
      for (each = weavecRtQuestions(); each != NULL; each = each->next) {
        int taken = 0;
        for (k = 0; k < count; ++k)
          taken = taken || shown[k] == each;
        if (!taken && (best == NULL || each->asked > best->asked))
          best = each;
      }
      if (best == NULL)
        break;
      shown[count++] = best;
      line.at = text;
      put(&line, "weavec: runtime: ");
      putUnsigned(&line, best->asked, 10);
      put(&line, " bounds found at ");
      put(&line, weavecRtSiteFile(&best->site) != NULL
                     ? weavecRtSiteFile(&best->site)
                     : "<unknown>");
      putNumber(&line, ":", best->site.line);
      putNumber(&line, ":", best->site.column);
      put(&line, " (");
      putFunction(&line, best->function != 0
                             ? (const char *)&best->function + best->function
                             : "?");
      put(&line, ", '");
      put(&line, best->declaration != 0
                     ? (const char *)&best->declaration + best->declaration
                     : "?");
      put(&line, "')");
      statLine(&line, text);
    }
  }
  {
    struct weavecRtSweepCounts last;
    weavecRtLastSweep(&last);
    line.at = text;
    put(&line, "weavec: runtime: sweeps took ");
    putUnsigned(&line, weavecRtSweepNanos / 1000000, 10);
    put(&line, " ms (longest ");
    putUnsigned(&line, weavecRtSweepLongest / 1000000, 10);
    put(&line, " ms); the last retained ");
    putUnsigned(&line, last.retained, 10);
    put(&line, " blocks (");
    putUnsigned(&line, last.retainedBytes, 10);
    put(&line, " bytes)");
    statLine(&line, text);
  }
  {
    /* RFC 0058 section 10: the types whose releases found a mark. */
    const unsigned long long *types = weavecRtReferencedByType();
    uint32_t type;
    for (type = 0; types != NULL && type < (1u << 16); ++type) {
      if (types[type] == 0)
        continue;
      line.at = text;
      put(&line, "weavec: runtime: ");
      putUnsigned(&line, types[type], 10);
      put(&line, " referenced releases of '");
      put(&line, type == 0 ? "?"
                           : weavecRtLayoutName(weavecRtTypeLayout(type)));
      put(&line, "'");
      statLine(&line, text);
    }
  }
  {
    size_t count;
    size_t bytes;
    weavecRtPoolStats(&count, &bytes);
    line.at = text;
    put(&line, "weavec: runtime: ");
    putUnsigned(&line, count, 10);
    put(&line, " pools holding ");
    putUnsigned(&line, bytes >> 10, 10);
    put(&line, " KiB of free slots");
    statLine(&line, text);
  }
  {
    size_t live;
    size_t quarantine;
    weavecRtPeaks(&live, &quarantine);
    line.at = text;
    put(&line, "weavec: runtime: at most ");
    putUnsigned(&line, live >> 20, 10);
    put(&line, " MiB of live slots and ");
    putUnsigned(&line, quarantine >> 20, 10);
    put(&line, " MiB of released ones waiting for a sweep");
    statLine(&line, text);
  }
  {
    /* RFC 0040 sections 2 and 7. */
    size_t entries;
    size_t bytes;
    weavecRtStoreStats(&entries, &bytes);
    line.at = text;
    put(&line, "weavec: runtime: ");
    putUnsigned(&line, entries, 10);
    put(&line, " stacks recorded (");
    putUnsigned(&line, bytes >> 10, 10);
    put(&line, " KiB)");
    statLine(&line, text);
    line.at = text;
    put(&line, "weavec: runtime: ");
    putUnsigned(&line, weavecRtUntrackedBytes() >> 20, 10);
    put(&line, " MiB of writable memory the runtime does not track (mappings "
               "the program or its libraries made: objects an allocator of "
               "their own carves from them are not checked)");
    statLine(&line, text);
  }
}

/*===-- One runtime per process (RFC 0038 section 1) -----------------------===*/

static int isRuntime(const char *path) {
  const char *slash = path != NULL ? strrchr(path, '/') : NULL;
  const char *name = slash != NULL ? slash + 1 : path;
  return name != NULL && strncmp(name, "libweavec_rt.", 13) == 0;
}

#if !defined(__APPLE__)
struct OtherRuntime {
  uintptr_t own;
  const char *found;
};

static int findOtherRuntime(struct dl_phdr_info *info, size_t size,
                            void *data) {
  struct OtherRuntime *search = (struct OtherRuntime *)data;
  (void)size;
  if (info->dlpi_addr != search->own && isRuntime(info->dlpi_name))
    search->found = info->dlpi_name;
  return search->found != NULL;
}
#endif

/* Another runtime's image in the process, or null. */
static const char *otherRuntime(const Dl_info *own) {
#if defined(__APPLE__)
  uint32_t i;
  for (i = 0; i < _dyld_image_count(); ++i)
    if ((const void *)_dyld_get_image_header(i) != own->dli_fbase &&
        isRuntime(_dyld_get_image_name(i)))
      return _dyld_get_image_name(i);
  return NULL;
#else
  struct OtherRuntime search = {(uintptr_t)own->dli_fbase, NULL};
  (void)dl_iterate_phdr(findOtherRuntime, &search);
  return search.found;
#endif
}

/* Two runtimes would mean two shadows and two heaps: images built by two
 * WeaveC versions, which the loader cannot reconcile, stop here. A process
 * whose allocator is another's (a guarded library loaded by a program
 * weavec-cc did not link, on Linux) is told so once. */
__attribute__((constructor)) static void checkProcess(void) {
  Dl_info own;
  const char *other;
  char text[1024];
  struct Line line = {text, text + sizeof text - 2};
  if (dladdr((const void *)checkProcess, &own) == 0 || own.dli_fname == NULL)
    return;
  other = otherRuntime(&own);
  /* A copy of the archive in an image another driver linked (RFC 0038
   * amendment 11) has another shadow descriptor than the one the process
   * resolves. */
  if (other == NULL) {
    Dl_info where;
    const void *shadow = dlsym(RTLD_DEFAULT, "__weavec_rt_shadow");
    if (shadow != NULL && shadow != (const void *)&__weavec_rt_shadow &&
        dladdr(shadow, &where) != 0)
      other = where.dli_fname;
  }
  if (other != NULL) {
    put(&line, "weavec: error: two WeaveC runtimes in one process (");
    put(&line, other);
    put(&line, " and ");
    put(&line, own.dli_fname);
    put(&line, "): build every image with one weavec-cc");
    *line.at++ = '\n';
    emit(text, (size_t)(line.at - text));
    _exit(127);
  }
#if !defined(__APPLE__)
  {
    const char *notes = getenv("WEAVEC_RT_NOTES");
    void *found = dlsym(RTLD_DEFAULT, "malloc");
    Dl_info where;
    Dl_info program;
    if ((notes != NULL && strcmp(notes, "0") == 0) || found == NULL ||
        dladdr(found, &where) == 0 || where.dli_fbase == own.dli_fbase)
      return;
    /* (Fast units ask nothing of the shadow of the program's heap.) */
    if (!weavecRtHostIsGuarded())
      return;
    /* A program that defines the allocator itself was told so when it was
     * linked. */
    if (dladdr((const void *)getauxval(AT_PHDR), &program) != 0 &&
        program.dli_fbase == where.dli_fbase)
      return;
    put(&line, "weavec: note: the program's allocator is not WeaveC's (");
    put(&line, where.dli_fname != NULL ? where.dli_fname : "?");
    put(&line, " serves it: the program was not linked by weavec-cc): "
               "accesses to its own blocks are not checked; preload ");
    put(&line, own.dli_fname);
    put(&line, " to check them");
    *line.at++ = '\n';
    emit(text, (size_t)(line.at - text));
  }
#endif
}
