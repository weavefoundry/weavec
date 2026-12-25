cmake_minimum_required(VERSION 3.21)
project(@NAME@ C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
# For `weavec check`.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Every file is safe C: what the rules reject does not compile.
add_compile_options(-fweavec-safe -Wall -Wextra)

add_library(@NAME@_lib src/words.c)
target_include_directories(@NAME@_lib PUBLIC src)

add_executable(@NAME@ src/main.c)
target_link_libraries(@NAME@ PRIVATE @NAME@_lib)

enable_testing()
add_executable(words_test test/words_test.c)
target_link_libraries(words_test PRIVATE @NAME@_lib)
add_test(NAME words COMMAND words_test)
