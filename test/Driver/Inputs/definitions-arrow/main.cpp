#include <memory>
#include <string>

// A '->' of another smart pointer, before the header.
struct Name {
  std::shared_ptr<std::string> text;
  bool empty() const { return text->empty(); }
};

#include "item.h"

int main() {
  Holder holder;
  return holder.next() - 2;
}
