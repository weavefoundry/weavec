#ifndef WORDS_H
#define WORDS_H

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

struct WordCount {
  std::string word;
  std::size_t count = 0;
};

// The words of `text` with how often each occurs, the most frequent first.
std::vector<WordCount> count_words(std::string_view text);

#endif
