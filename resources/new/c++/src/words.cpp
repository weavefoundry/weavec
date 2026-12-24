#include "words.h"

#include <algorithm>
#include <map>
#include <utility>

std::vector<WordCount> count_words(std::string_view text) {
  constexpr std::string_view separators = " \t\r\n";
  std::map<std::string, std::size_t, std::less<>> counts;
  while (true) {
    const std::size_t start = text.find_first_not_of(separators);
    if (start == std::string_view::npos)
      break;
    text.remove_prefix(start);
    const std::string_view word = text.substr(0, text.find_first_of(separators));
    ++counts[std::string(word)];
    text.remove_prefix(word.size());
  }

  std::vector<WordCount> words;
  words.reserve(counts.size());
  for (const auto &[word, count] : counts)
    words.push_back({word, count});
  // The most frequent first; words as frequent as each other, by name.
  std::ranges::sort(words, [](const WordCount &a, const WordCount &b) {
    return a.count != b.count ? a.count > b.count : a.word < b.word;
  });
  return words;
}
