// RFC 0059 amendment 11: a file that says WEAVEC_SAFE_FILE is compiled as
// safe by the build, whatever its flags are; one that does not say it, nor
// its flags, is named.
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: sed "s|DIR|%/t|g" db.json > compile_commands.json
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec check | FileCheck %s
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec check | FileCheck %s
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec check marked.c | FileCheck %s --check-prefix=MARKED --implicit-check-not="as safe"
// CHECK: weavec: the build does not compile 1 of 3 files as safe: add -fweavec-safe to its flags, or WEAVEC_SAFE_FILE to the files
// MARKED: weavec: no errors

//--- db.json
[{"directory": "DIR", "file": "marked.c", "arguments": ["cc", "-c", "marked.c"]},
 {"directory": "DIR", "file": "flagged.c", "arguments": ["cc", "-fweavec-safe", "-c", "flagged.c"]},
 {"directory": "DIR", "file": "plain.c", "arguments": ["cc", "-c", "plain.c"]}]
//--- marked.c
#include <weavec.h>
WEAVEC_SAFE_FILE
int marked(void) { return 0; }
//--- flagged.c
int flagged(void) { return 1; }
//--- plain.c
int plain(void) { return 2; }
