// RFC 0059 amendment 17: `weavec check` says which build's flags it used where
// there are several, and that a CMakeLists.txt changed since it was configured.
// RUN: rm -rf %t && split-file %s %t && mkdir -p %t/build/safe %t/build/plain/CMakeFiles
// RUN: sed "s|DIR|%/t|g; s|FLAG|-fweavec-safe|" %t/commands.in > %t/build/safe/compile_commands.json
// RUN: sed "s|DIR|%/t|g; s|FLAG|-O2|" %t/commands.in > %t/build/plain/compile_commands.json
// RUN: echo "CMAKE_HOME_DIRECTORY:INTERNAL=%/t" > %t/build/safe/CMakeCache.txt
// RUN: touch -t 203001010000 %t/build/safe/compile_commands.json
// RUN: touch -t 202001010000 %t/CMakeLists.txt %t/src/CMakeLists.txt
// RUN: cd %t && %weavec check | FileCheck %s
// RUN: touch -t 203101010000 %t/src/CMakeLists.txt
// RUN: cd %t && %weavec check | FileCheck %s --check-prefixes=CHECK,NEWER
// A build that is named, or linked to, is the one.
// RUN: cd %t && %weavec check -p build/safe | FileCheck %s --check-prefix=NAMED
// RUN: cd %t && rm -r build/plain && ln -s build/safe/compile_commands.json compile_commands.json
// RUN: cd %t && %weavec check | FileCheck %s --check-prefix=NAMED
// CHECK: weavec: no errors
// CHECK: weavec: checked with the flags of build/safe/compile_commands.json, and not of build/plain/compile_commands.json (name another build with '-p <dir>')
// NEWER-NEXT: weavec: changed since the build was configured, so what it adds is not seen (configure the build again?): src/CMakeLists.txt
// CHECK-NOT: configure
// NAMED: weavec: no errors
// NAMED-NOT: with the flags of

//--- commands.in
[{"directory": "DIR", "file": "DIR/src/main.c",
  "arguments": ["cc", "FLAG", "-c", "DIR/src/main.c"]}]
//--- CMakeLists.txt
//--- src/CMakeLists.txt
//--- src/main.c
int main(void) { return 0; }
