// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify %cxx_threads %s

// RFC 0046, amendment 46: the note names the member that is the reason, below
// one that has a lock of its own.

#include <memory>
#include <mutex>
#include <thread>

#include <weavec.h>

struct WEAVEC_ALIASED Storage {
  int count = 0;
};
class WEAVEC_ALIASED Database {
public:
  Database() : storage_(std::make_unique<Storage>()) { catalog_ = storage_.get(); }
  void add() WEAVEC_BORROWED { ++storage_->count; }

private:
  std::unique_ptr<Storage> storage_;
  Storage *catalog_ = nullptr;
};
class Shared {
  std::mutex mutex_;
  Database database_;

public:
  void add() WEAVEC_BORROWED {
    const std::lock_guard lock(mutex_);
    database_.add();
  }
};
class Server {
  Shared shared_;
  std::jthread worker_; // expected-note {{'catalog_' of 'Database' points to 'Storage', which another thread could change at the same time; keep an owner or an index instead, or point to an object that is safe to share}}

public:
  Server() WEAVEC_ESCAPES : worker_([this] { shared_.add(); }) {} // expected-error {{'this' is shared with the thread in 'worker_', and 'Server' is not safe to share [weavec-safe:thread-share]}} expected-note {{'weavec explain thread-share c++' explains this rule}}
  Server(const Server &) = delete;
  Server &operator=(const Server &) = delete;
};

// A member with no lock is the reason itself.
class Plain {
public:
  int count = 0;
};
class Unlocked {
  Plain plain_;
  std::jthread worker_; // expected-note {{'plain_' is a member with no lock; give 'Unlocked' a 'std::mutex' member, make 'plain_' 'const' or a 'std::atomic'}}

public:
  Unlocked() WEAVEC_ESCAPES : worker_([this] { ++plain_.count; }) {} // expected-error {{'this' is shared with the thread in 'worker_', and 'Unlocked' is not safe to share [weavec-safe:thread-share]}}
  Unlocked(const Unlocked &) = delete;
  Unlocked &operator=(const Unlocked &) = delete;
};
