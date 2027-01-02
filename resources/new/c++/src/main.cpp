#include "words.h"

#include <iostream>
#include <iterator>
#include <string>

int main() {
  const std::string text(std::istreambuf_iterator<char>(std::cin), {});
  for (const WordCount &each : count_words(text))
    std::cout << each.count << ' ' << each.word << '\n';
  return 0;
}
