// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0044 §5: moving a member out of a parameter leaves its other members
// where they are: the move assignment and the move constructor that everybody
// writes. What pointed into the member is stale, and so is the whole object
// until the member is assigned again.

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class Connection {
public:
  Connection() = default;
  Connection(Connection &&other) noexcept
      : state_(std::move(other.state_)), id_(std::exchange(other.id_, 0)) {}
  Connection &operator=(Connection &&other) noexcept {
    if (this != &other) {
      state_ = std::move(other.state_);
      id_ = std::exchange(other.id_, 0);
      name_ = std::move(other.name_);
    }
    return *this;
  }

private:
  std::weak_ptr<int> state_;
  int id_ = 0;
  std::string name_;
};

struct Parts {
  std::string name;
  std::vector<int> numbers;
};

void takes(Parts &&parts);
void show(std::string_view text);

std::size_t others(Parts &&parts) {
  const std::string name = std::move(parts.name);
  parts.numbers.push_back(1);
  return parts.numbers.size();
}

void moved(Parts &&parts) {
  const std::string name = std::move(parts.name);
  show(parts.name); // expected-error {{'name' is used after it was moved}}
}

void whole(Parts &&parts) {
  const std::string name = std::move(parts.name);
  takes(std::move(parts)); // expected-error {{'parts' is used while its member 'name' is moved}}
}

void into(Parts &&parts) {
  const std::string_view view = parts.name;
  const std::string name = std::move(parts.name);
  show(view); // expected-error {{'view' points into 'parts.name', which was moved}}
}

void sibling(Parts &&parts) {
  const int &first = parts.numbers[0];
  const std::string name = std::move(parts.name);
  show(name + std::to_string(first));
}

void alias(Parts &&parts) {
  Parts &same = parts;
  const std::string name = std::move(parts.name);
  show(same.name); // expected-error {{'same' points into 'parts.name', which was moved}}
}

void all(Parts &&parts) {
  Parts own = std::move(parts);
  own.numbers.push_back(static_cast<int>(parts.numbers.size()));
  // expected-error@-1 {{'parts' is used after it was moved}}
  // expected-error@-2 {{'parts' points into 'parts', which was moved}}
}
