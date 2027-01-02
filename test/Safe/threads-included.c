// RFC 0041 amendment 33: a source file that another one includes is a part of
// it: what no header has, only the files that are compiled together use.
// RUN: echo '#include "%/S/threads-loose-structs.c"' > %t.loose.c
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %t.loose.c
// RUN: echo '#include "%/S/threads-settled-owners.c"' > %t.settled.c
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %t.settled.c
// RUN: echo '#include "%/S/threads-globals.c"' > %t.globals.c
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %t.globals.c
