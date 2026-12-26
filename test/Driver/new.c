// RFC 0059 §9: `weavec new` starts a project that passes its own check with
// nothing exempt, runs, and passes its test; it writes nothing over a file;
// and its AGENTS.md is the instructions of `weavec agents` for its language.
//
// RUN: rm -rf %t && mkdir -p %t && cd %t
// RUN: %weavec new --lang=c one | FileCheck %s --check-prefix=C
// RUN: cd %t/one && env WEAVEC_CACHE_DIR=%t/cache %weavec check --deny-exempt src test -- -Isrc | FileCheck %s --check-prefix=CLEAN
// RUN: cd %t/one && %weavec_cc -fweavec-safe -Wall -Wextra -Werror -Isrc src/words.c test/words_test.c -o test-one && env WEAVEC_RT_LEAKS=1 ./test-one
// RUN: cd %t/one && %weavec_cc -O2 -fweavec-safe -Isrc src/words.c src/main.c -o one && echo "a b  a" | ./one a c | FileCheck %s --check-prefix=RUNC
// RUN: cd %t && %weavec new "2nd project" | FileCheck %s --check-prefix=CXX
// RUN: cd "%t/2nd project" && env WEAVEC_CACHE_DIR=%t/cache %weavec check --deny-exempt src test -- -Isrc -std=c++23 | FileCheck %s --check-prefix=CLEAN
// RUN: cd "%t/2nd project" && %weavec_cxx -std=c++23 -fweavec-safe -Wall -Wextra -Werror -Isrc src/words.cpp test/words_test.cpp -o test-two && env WEAVEC_RT_LEAKS=1 ./test-two
// RUN: cd "%t/2nd project" && %weavec_cxx -std=c++23 -O2 -fweavec-safe -Isrc src/words.cpp src/main.cpp -o two && echo "a b  a" | ./two | FileCheck %s --check-prefix=RUNCXX
// RUN: cd %t && not grep -r "@" one "2nd project" --include=*.txt --include=*.md --include=*.json --include=*.h
//
// RUN: %weavec agents --lang=c > c.md && %weavec agents > both.md
// RUN: FileCheck %s --check-prefix=AGENTS < c.md
// RUN: FileCheck %s --check-prefix=BOTH < both.md
// RUN: sed -n "/^## Memory safety/,\$p" one/AGENTS.md | cmp - c.md
//
// RUN: rm one/src/main.c one/AGENTS.md
// RUN: not %weavec new --lang=c one 2>&1 | FileCheck %s --check-prefix=THERE
// RUN: ls one | not grep AGENTS.md
// RUN: not %weavec new 2>&1 | FileCheck %s --check-prefix=USAGE

// C: weavec: 'one', a project in safe C, is in one:
// C: src/words.c
// C: next: cd one && cmake --preset checked && weavec check
// CXX: weavec: 'app_2nd_project', a project in safe C++, is in 2nd project:
// CXX: src/words.cpp
// CLEAN: weavec: no errors (3 compiles checked;
// RUNC: 3 words
// RUNC-NEXT: 2 a
// RUNC-NEXT: 0 c
// RUNCXX: 2 a
// RUNCXX-NEXT: 1 b
// AGENTS: ## Memory safety
// AGENTS-NOT: ### Safe C++
// AGENTS: ### Safe C
// AGENTS: ### Code from elsewhere
// BOTH: ### Safe C++
// BOTH: ### Safe C{{$}}
// THERE: weavec: new: '{{.*}}CMakePresets.json' is there already; nothing is written
// USAGE: weavec: new: name a directory
