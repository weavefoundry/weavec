# @NAME@

Say here what the program does.

## Build and test

```sh
weavec check --deny-exempt        # the rules, in seconds, without a build
cmake --preset checked            # once, and after adding a file to CMakeLists.txt
cmake --build --preset checked
ctest --preset checked
```

`cmake --preset fast` configures the optimized build in the same way.

- `src/` has the code, a library that `main` and the tests link.
- `test/` has a program for each test, registered in `CMakeLists.txt`.

