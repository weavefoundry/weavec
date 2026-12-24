// What the landing page shows: programs, and what weavec-cc and the programs
// printed for them (Linux x86-64). Frames of the C library are left out.

export const indexing = `int get(struct vec *v, size_t i) {
  return v->data[i];
}`;

/** The report of `./vec <index>`, whose heap object holds four ints. */
export function overflow(index: number): string {
  const offset = index * 4;
  const address = (0x778480000000 + offset).toString(16);
  return `weavec: heap-buffer-overflow at vec.c:9:43: read of 4 bytes at 0x${address}
    #0 0x558eb321d32a in get vec.c:9:43
    #1 0x558eb321d5f2 in main vec.c:15:18
weavec: 0x${address} is ${offset - 16} bytes after the 16-byte heap object of type 'int' at 0x778480000000, allocated by thread T0:
    #0 0x558eb321d447 in main vec.c:12:19
weavec: summary: heap-buffer-overflow at vec.c:9:43 in get (thread T0)`;
}

export const levels = [
  {
    name: 'Guarded',
    href: '/guides/build-integration/',
    link: 'Add it to your build',
    text: [
      'Change the compiler, not the code. A few instructions before each access ask the runtime whether those bytes belong to a live object, and the runtime hands a freed block out again only when no pointer to it is left.',
      'A bad access stops the program with its stack, the object it missed, and where that object was allocated and freed.',
    ],
    code: `$ weavec-cc -O2 session.c -o session
$ ./session
weavec: heap-use-after-free at session.c:17:21: read of 4 bytes at 0x76ab00000008
    #0 0x56553ddf0358 in main session.c:17:21
weavec: 0x76ab00000008 is 8 bytes inside the 16-byte heap block of type 'struct session' at 0x76ab00000000, released by thread T0:
    #0 0x56553ddf0437 in close_session session.c:9:3
    #1 0x56553ddf02ec in main session.c:16:3
weavec: the block was allocated by thread T0:
    #0 0x56553ddf0189 in main session.c:13:23
weavec: summary: heap-use-after-free at session.c:17:21 in main (thread T0)`,
  },
  {
    name: 'Safe C',
    href: '/guides/safe-c/',
    link: 'Write Safe C',
    text: [
      'Mark a function <code>WEAVEC_SAFE</code>, or a whole file with <code>-fweavec-safe</code>, and the same mistake no longer compiles. Pointers say what they own and how far they reach; local rules check the rest.',
      'Every error names its rule, and says what to write instead.',
    ],
    code: `$ weavec-cc -c session.c
session.c:20:18: error: 's' is used after it was moved to 'close_session' [weavec-safe:owner-moved]
   20 |   printf("%d\\n", s->requests);
      |                  ^
session.c:19:3: note: moved here; use it before this, or keep what you need from it in a local first
   19 |   close_session(s);
      |   ^`,
  },
  {
    name: 'Safe C++',
    href: '/guides/safe-cxx/',
    link: 'Write Safe C++',
    text: [
      'The same checks over the standard library you already use: moves, references, iterators, views, lambdas and threads. There is no new syntax.',
      'A reference kept across <code>push_back</code>, a <code>string_view</code> of a temporary, or an unguarded shared member stops the compile.',
    ],
    code: `$ weavec-c++ -fweavec-safe -std=c++20 -c names.cpp
names.cpp:9:16: error: 'first' points into 'names', which 'push_back' may have changed [weavec-safe:stale-borrow]
    9 |   std::cout << first << '\\n';
      |                ^
names.cpp:8:9: note: changed here; take 'first' again after this, or keep an index instead of a reference
    8 |   names.push_back("edsger");
      |         ^`,
  },
];

export const builds = [
  { label: 'Make', code: '$ make CC=weavec-cc CXX=weavec-c++\n$ make check' },
  {
    label: 'CMake',
    code: '$ cmake -B build -DCMAKE_C_COMPILER=weavec-cc -DCMAKE_CXX_COMPILER=weavec-c++\n$ cmake --build build && ctest --test-dir build',
  },
  {
    label: 'configure',
    code: '$ ./configure CC=weavec-cc CXX=weavec-c++\n$ make && make check',
  },
  {
    label: 'Meson',
    code: '$ CC=weavec-cc CXX=weavec-c++ meson setup build\n$ meson test -C build',
  },
];
