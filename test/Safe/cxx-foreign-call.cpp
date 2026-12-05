// RFC 0057 in Safe C++: a contract is a free function's declaration
// (extern "C" or not); a member function has none; the borrow rules follow
// the contract's annotations at its calls; a pointer through '...' with no
// format is foreign-call when the unit compiles; and a row of the table
// that keeps its argument is a kept parameter to the rules.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <cstddef>
#include <memory>
#include <pthread.h>
#include <string>
#include <vector>

extern "C" {
struct lib_db;
WEAVEC_FOREIGN lib_db *WEAVEC_OWNED lib_db_open(const char *WEAVEC_NULL_TERMINATED path);
WEAVEC_FOREIGN void lib_db_close(lib_db *WEAVEC_OWNED db);
WEAVEC_FOREIGN const char *WEAVEC_NULL_TERMINATED lib_db_text(lib_db *db WEAVEC_LIFETIMEBOUND);
WEAVEC_FOREIGN int lib_db_step(lib_db *db);
WEAVEC_FOREIGN int lib_db_put(lib_db *db, const unsigned char *WEAVEC_COUNTED_BY(n) blob, std::size_t n);
WEAVEC_FOREIGN void lib_db_watch(lib_db *db, int *WEAVEC_ESCAPES flag);
int lib_db_config(lib_db *db, int option, ...);
}
WEAVEC_FOREIGN int lib_cxx_sum(const int *WEAVEC_COUNTED_BY(n) values, std::size_t n);

// A member of the library's struct (WEAVEC_FOREIGN_FIELD is two typedefs,
// since C++ takes no attribute after `__typeof__(...)`), in a linkage
// specification and in a namespace.
extern "C" {
struct lib_stream { const unsigned char *next_in; unsigned avail_in; int *owner; };
WEAVEC_FOREIGN_FIELD(lib_stream, next_in, WEAVEC_COUNTED_BY(avail_in));
WEAVEC_FOREIGN_FIELD(lib_stream, avail_in, WEAVEC_COUNTED_BY(4)); // expected-error {{WEAVEC_FOREIGN_FIELD names 'avail_in' of 'lib_stream', which is no pointer member of a struct or a union [weavec-safe:bad-annotation]}}
WEAVEC_FOREIGN int lib_stream_step(lib_stream *stream);
}
namespace lib {
struct Span { const int *first; unsigned count; };
WEAVEC_FOREIGN_FIELD(Span, first, WEAVEC_COUNTED_BY(count));
WEAVEC_FOREIGN_FIELD(lib::Span, first, WEAVEC_COUNTED_BY(8)); // expected-error {{a second WEAVEC_FOREIGN_FIELD for 'first' of 'lib::Span' says something else than the first [weavec-safe:bad-annotation]}}
}

int feeds(const std::vector<unsigned char> &in) {
  lib_stream stream{};
  const unsigned char *data = in.data();
  const unsigned size = static_cast<unsigned>(in.size());
  stream.next_in = data;
  stream.avail_in = size;
  int status = lib_stream_step(&stream);
  lib::Span span{};
  return status + (span.count != 0 ? span.first[span.count - 1] : 0);
}

struct Widget {
  WEAVEC_FOREIGN int measure(const char *text); // expected-error {{WEAVEC_FOREIGN is on the member function 'measure': a contract is a function's own declaration, and a member is declared in its class [weavec-safe:bad-annotation]}}
};

// Safe C++ takes no raw owner (raw-owner, RFC 0044): the two functions
// that move the handle between the library and the unique_ptr are guarded,
// and the audit lists them.
struct Closer {
  WEAVEC_GUARDED void operator()(lib_db *db) const { lib_db_close(db); }
};

class Database {
public:
  WEAVEC_GUARDED explicit Database(const std::string &path)
      : db(lib_db_open(path.c_str())) {}
  int put(const std::vector<unsigned char> &blob) {
    return lib_db_put(db.get(), blob.data(), blob.size());
  }
  int step() { return lib_db_step(db.get()); }
  std::string text() { return std::string(lib_db_text(db.get())); }

private:
  std::unique_ptr<lib_db, Closer> db;
};

int uses(const std::string &path, const std::vector<int> &values) {
  Database database(path);
  std::vector<unsigned char> blob{1, 2, 3};
  return database.put(blob) + database.step() +
         static_cast<int>(database.text().size()) +
         lib_cxx_sum(values.data(), values.size());
}

int stores(lib_db *db, pthread_key_t key) {
  int local = 0;
  lib_db_watch(db, &local);            // expected-error {{a borrow of 'local' is stored in what 'lib_db_watch' keeps, which outlives it [weavec-safe:escape]}}
  pthread_setspecific(key, &local);    // expected-error {{a borrow of 'local' is stored in what 'pthread_setspecific' keeps, which outlives it [weavec-safe:escape]}}
  char name[8] = "name";
  return lib_db_config(db, 1, 2) +
         lib_db_config(db, 2, name);   // expected-error {{a pointer is passed to 'lib_db_config' through '...', where no contract says what is done with it [weavec-safe:foreign-call]}}
}
