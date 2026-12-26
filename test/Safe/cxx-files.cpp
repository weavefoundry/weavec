// C's handles in Safe C++ (RFC 0044, amendment 22): a smart pointer with a
// deleter of its own owns one, `release()` hands it to the function that
// closes it, and what was closed is not used.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <cstdio>
#include <dirent.h>
#include <memory>
#include <string>
#include <weavec.h>

extern "C" {
struct lib_db;
WEAVEC_FOREIGN lib_db *WEAVEC_OWNED lib_db_open(const char *WEAVEC_NULL_TERMINATED path);
WEAVEC_FOREIGN int lib_db_close(lib_db *WEAVEC_OWNED db);
WEAVEC_FOREIGN int lib_db_step(lib_db *db);
}

struct Close {
  void operator()(std::FILE *file) const { std::fclose(file); }
  void operator()(lib_db *db) const { lib_db_close(db); }
};
using File = std::unique_ptr<std::FILE, Close>;
using Pipe = std::unique_ptr<std::FILE, int (*)(std::FILE *)>;
using Database = std::unique_ptr<lib_db, Close>;

bool save(const std::string &path, const std::string &text) {
  File out(std::fopen(path.c_str(), "w"));
  if (!out)
    return false;
  const bool all =
      std::fwrite(text.data(), 1, text.size(), out.get()) == text.size();
  return std::fclose(out.release()) == 0 && all;
}
int run(const std::string &command) {
  Pipe pipe(popen(command.c_str(), "r"), pclose);
  return pipe ? std::fgetc(pipe.get()) : -1;
}
int step(const std::string &path) {
  Database db(lib_db_open(path.c_str()));
  return db ? lib_db_step(db.get()) : -1;
}
bool twice(File file) {
  return std::fclose(file.get()) == 0; // expected-error {{'fclose' releases what another object owns and releases too [weavec-safe:raw-owner]}}
}
int hands(File file) {
  std::FILE *raw = file.release(); // expected-error {{'release' takes a block away from the object that owns it [weavec-safe:raw-owner]}}
  return std::fgetc(raw);
}
void wrong(const char *path) {
  std::unique_ptr<std::FILE> file(std::fopen(path, "r")); // expected-error {{a raw pointer is handed to 'unique_ptr' to own [weavec-safe:raw-owner]}}
}

int after(const char *path) {
  std::FILE *file = std::fopen(path, "r");
  if (file == nullptr)
    return -1;
  std::fclose(file);
  return std::fgetc(file); // expected-error {{'file' is used after 'fclose' released it [weavec-safe:owner-moved]}}
}
int maybe(const char *path) {
  std::FILE *file = std::fopen(path, "r");
  if (file == nullptr)
    return -1;
  const int c = std::fgetc(file);
  if (c < 0)
    std::fclose(file);
  std::fclose(file); // expected-error {{'file' is used after 'fclose' released it [weavec-safe:owner-moved]}}
  return c;
}
int each(const char *path) {
  int sum = 0;
  for (int i = 0; i < 3; ++i) {
    std::FILE *file = std::fopen(path, "r");
    if (file == nullptr)
      return -1;
    sum += std::fgetc(file);
    std::fclose(file);
  }
  return sum;
}
int closed(lib_db *db) {
  lib_db_close(db);
  return lib_db_step(db); // expected-error {{'db' is used after 'lib_db_close' released it [weavec-safe:owner-moved]}}
}

class Log {
public:
  explicit Log(const std::string &path)
      : file_(std::fopen(path.c_str(), "a")) {}
  ~Log() {
    if (file_ != nullptr)
      std::fclose(file_);
  }
  Log(const Log &) = delete;
  Log &operator=(const Log &) = delete;

  bool left() {
    return std::fclose(file_) == 0; // expected-error {{'file_' still points to what 'fclose' released when the function returns [weavec-safe:owner-moved]}}
  }
  bool close() {
    if (file_ == nullptr)
      return true;
    const int result = std::fclose(file_);
    file_ = nullptr;
    return result == 0;
  }

private:
  std::FILE *file_;
};

int entries(const char *path) {
  DIR *directory = opendir(path);
  if (directory == nullptr)
    return -1;
  int n = 0;
  while (const dirent *entry = readdir(directory))
    n += entry->d_name[0] != '.';
  closedir(directory);
  return n;
}
