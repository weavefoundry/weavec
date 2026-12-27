// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 142: which alternative of a std::variant a value becomes.
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

using Text = std::variant<std::string_view, std::string>;
struct Str {
  Text text;
};
Text converted(std::string s) { return std::move(s); }
Text in_place(std::string s) { return Text(std::in_place_type<std::string>, std::move(s)); }
Text by_index(std::string s) { return Text(std::in_place_index<1>, s); }
Str braces(std::string s) { return Str{std::move(s)}; }
Str through_local(std::string s) {
  Text text = std::move(s);
  return {std::move(text)};
}
Str assigned(std::string s) {
  Str r;
  r.text = std::move(s);
  return r;
}
Str emplaced(std::string s) {
  Str r;
  r.text.emplace<std::string>(std::move(s));
  return r;
}
Text emplaced_index(std::string s) {
  Text v;
  v.emplace<1>(s);
  return v;
}
std::optional<Text> maybe(std::string s) { return Text(std::move(s)); }
Text view_in_place(std::string s) {
  return Text(std::in_place_type<std::string_view>, s); // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
Text view_by_index(std::string s) {
  return Text(std::in_place_index<0>, s); // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
Text view(std::string s) {
  return Text(std::string_view(s)); // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
Text view_emplaced(std::string s) {
  Text v;
  v.emplace<std::string_view>(s);
  return v; // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
Text view_emplaced_index(std::string s) {
  Text v;
  v.emplace<0>(s);
  return v; // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
std::pair<std::string_view, std::string> pair(std::string s) {
  return {s, "x"}; // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
