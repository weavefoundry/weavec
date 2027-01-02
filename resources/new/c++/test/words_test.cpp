#include "words.h"

#include <iostream>
#include <string_view>

class Checks {
public:
  void expect(bool condition, std::string_view what) {
    if (condition)
      return;
    std::cerr << "FAILED: " << what << '\n';
    ++failures_;
  }
  int status() const { return failures_ == 0 ? 0 : 1; }

private:
  int failures_ = 0;
};

int main() {
  Checks checks;
  const std::vector<WordCount> words = count_words("the cat and the dog");
  checks.expect(words.size() == 4, "four words");
  checks.expect(words.at(0).word == "the", "the most frequent is first");
  checks.expect(words.at(0).count == 2, "'the' occurs twice");
  checks.expect(count_words(" \n").empty(), "nothing but space");
  return checks.status();
}
