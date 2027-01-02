// A member initializer that Clang rejects has no type: the rules go on without
// it, and the error is what the compiler says.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
struct Server;

class Session {
public:
  Session(Session &&other)
      : server_(no_such(other.server_, nullptr)) {} // expected-error {{use of undeclared identifier 'no_such'}}
  explicit Session(int) : server_(nullptr, nullptr) {} // expected-error {{excess elements}}

private:
  Server *server_;
};
