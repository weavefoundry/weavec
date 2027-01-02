// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 143: what the views in an object point to is apart from
// the object, for a function that is given it; its callers see to that.
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct Item {
  std::string name;
  std::string_view word;
  int n = 0;
  void grow() { name += "x"; }
  void any();
  std::string_view view() const { return word; }
  std::string_view unseen() const;
};
std::size_t use(Item &item);
std::size_t look(const Item &item);

// What the views in a parameter's object point to is not in the object.
std::size_t copied(Item &item) {
  const std::string_view word = item.word;
  item.grow();
  return word.size();
}
std::size_t returned(Item &item) {
  const std::string_view word = item.view();
  item.grow();
  return word.size();
}
std::size_t owned(Item &item) {
  const std::string_view word = item.name;
  item.grow();
  return word.size(); // expected-error {{'word' points into 'item.name', which 'grow' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t not_seen(Item &item) {
  const std::string_view word = item.unseen();
  item.grow();
  return word.size(); // expected-error {{'word' points into 'item.name', which 'grow' may have changed [weavec-safe:stale-borrow]}}
}
struct Many {
  std::string own;
  std::string_view view;
  std::span<std::string> all;
  std::vector<Item> items;
  void change_all() { all[0] += "x"; }
  void change_own() { own += "x"; }
  void change_items() { items[0].grow(); }
};
std::size_t beside(Many &many) {
  const std::string_view view = many.view;
  many.change_own();
  return view.size();
}
std::size_t through_a_view(Many &many) {
  const std::string_view view = many.view;
  many.change_all();
  return view.size(); // expected-error {{'view' points into 'many', which the call to 'change_all' may reach through its object [weavec-safe:stale-borrow]}}
}
std::size_t of_an_element(Many &many) {
  const std::string_view word = many.items[0].word;
  many.change_items();
  return word.size();
}
std::size_t in_an_element(Many &many) {
  const std::string_view word = many.items[0].name;
  many.change_items();
  return word.size(); // expected-error {{'word' points into 'many.items', which 'change_items' may have changed [weavec-safe:stale-borrow]}}
}

// So no caller gives an object that holds a view of itself.
std::size_t itself() {
  Item item;
  item.word = item.name;
  return use(item); // expected-error {{'item' holds a borrow of 'item.name', a part of itself, and 'use' may change it [weavec-safe:call-alias]}}
}
std::size_t by_reference() {
  Item item;
  item.word = item.name;
  Item &same = item;
  return use(same); // expected-error {{'item' holds a borrow of 'item.name', a part of itself, and 'use' may change it [weavec-safe:call-alias]}}
}
std::size_t element() {
  std::vector<Item> items(2);
  items[0].word = items[1].name;
  return use(items[0]); // expected-error {{'items' holds a borrow of what 'items' owns, and 'use' may change it [weavec-safe:call-alias]}}
}
std::size_t of_array() {
  Item items[2];
  items[0].word = items[1].name;
  return use(items[0]); // expected-error {{'items' holds a borrow of 'items.name', a part of itself, and 'use' may change it [weavec-safe:call-alias]}}
}
std::size_t only_read() {
  Item item;
  item.word = item.name;
  return look(item) + item.view().size();
}
std::size_t given_up() {
  Item item;
  item.word = item.name;
  item.word = "";
  return use(item);
}
std::size_t by_lambda() {
  Item item;
  item.word = item.name;
  const auto change = [&] { item.name += "x"; };
  change(); // expected-error {{'item' holds a borrow of 'item.name', a part of itself, and the lambda that is called may change it [weavec-safe:call-alias]}}
  return item.word.size();
}
std::size_t changed_here() {
  std::vector<Item> items(2);
  items[0].word = items[0].name;
  items[0].name += "x";
  return items[0].word.size(); // expected-error {{'items' points into 'items', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
}
struct View {
  std::string_view word;
};
struct Refers {
  std::string text;
  const View &view;
  void any();
};
void around() {
  View view;
  Refers refers{.text = "abc", .view = view};
  view.word = refers.text;
  refers.any(); // expected-error {{'view' holds a borrow of 'refers.text', and 'refers' leads to it, and 'any' may change it [weavec-safe:call-alias]}}
}
void apart() {
  const std::string other = "abc";
  View view{other};
  Refers refers{.text = "abc", .view = view};
  refers.any();
}

// Nor one whose member may change what another points into.
struct Pair {
  std::span<std::string> all;
  std::string_view one;
};
struct Holder {
  std::vector<std::string> &all;
  std::string_view one;
};
std::size_t use(Pair &pair) {
  const std::string_view one = pair.one;
  pair.all[0] += "x";
  return one.size();
}
std::size_t use(const Holder &holder) {
  const std::string_view one = holder.one;
  holder.all.clear();
  return one.size();
}
std::size_t pair_of_one() {
  std::vector<std::string> all(2);
  Pair pair{all, all[0]};
  return use(pair); // expected-error {{'one' of 'pair' may point into 'all', which 'use' may change through its member 'all' [weavec-safe:call-alias]}}
}
std::size_t assigned() {
  std::vector<std::string> all(2);
  Pair pair;
  pair.all = all;
  pair.one = all[0];
  return use(pair); // expected-error {{'one' of 'pair' may point into 'all', which 'use' may change through its member 'all' [weavec-safe:call-alias]}}
}
std::size_t holder_of_one() {
  std::vector<std::string> all(2);
  return use(Holder{all, all[0]}); // expected-error {{'one' of 'Holder{all, all[0]}' may point into 'all', which 'use' may change through its member 'all' [weavec-safe:call-alias]}}
}
std::size_t pair_of_two() {
  std::vector<std::string> all(2);
  const std::string other = "x";
  Pair pair{all, other};
  return use(pair) + use(Holder{all, other});
}
