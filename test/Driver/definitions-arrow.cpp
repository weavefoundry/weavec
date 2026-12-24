// RFC 0051 §5.1: two units that read one header agree on its classes,
// whatever each did before it. (Clang's ODR hash of a class whose member
// function uses `->` on a smart pointer depends on the unit's earlier ones.)
// RUN: rm -rf %t && mkdir -p %t && cp %S/Inputs/definitions-arrow/* %t/
// RUN: cd %t && %weavec_cxx -std=c++20 -O1 -fweavec-safe main.cpp item.cpp -o prog 2>&1 | count 0
// RUN: %t/prog
