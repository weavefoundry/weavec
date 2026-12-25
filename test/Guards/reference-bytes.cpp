// The bytes of an object a safe function reaches through a reference or
// `this` end where the object does, also when it is a caller's local in a
// plain frame, with no redzone after it (RFC 0056, amendment 48); and so do
// those of an address handed to the C library as a `sockaddr` (RFC 0047,
// amendment 23).
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t 0 | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t 1 2>&1 | FileCheck %s --check-prefix=READ
// RUN: not --crash %t 2 2>&1 | FileCheck %s --check-prefix=WRITE
// RUN: not --crash %t 3 2>&1 | FileCheck %s --check-prefix=SELF
// RUN: not --crash %t 4 2>&1 | FileCheck %s --check-prefix=STEP
// RUN: not --crash %t 5 2>&1 | FileCheck %s --check-prefix=BIND
// RUN: not --crash %t 6 2>&1 | FileCheck %s --check-prefix=NAME
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full 0 | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t.full 1 2>&1 | FileCheck %s --check-prefix=READ
// RUN: not --crash %t.full 5 2>&1 | FileCheck %s --check-prefix=BIND

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <sys/socket.h>

struct Point {
  int x = 1, y = 2, z = 3, w = 4;
  [[gnu::noinline]] int sum(std::size_t bytes) const {
    std::array<char, 400> copy{};
    std::memcpy(copy.data(), this, bytes);
    return copy[0] + copy[4];
  }
};

[[gnu::noinline]] int reads(const Point &from, std::size_t bytes) {
  std::array<char, 400> copy{};
  std::memcpy(copy.data(), &from, bytes);
  return copy[0] + copy[4];
}
[[gnu::noinline]] void writes(Point &to, std::size_t bytes) {
  std::memset(&to, 0, bytes);
}
[[gnu::noinline]] int steps(const Point &from, std::size_t at) {
  return reinterpret_cast<const char *>(&from)[at];
}
[[gnu::noinline]] int binds(const sockaddr_in &address, socklen_t bytes) {
  return ::bind(-1, reinterpret_cast<const sockaddr *>(&address), bytes);
}
[[gnu::noinline]] int names(socklen_t bytes) {
  sockaddr_in address{};
  return ::getsockname(-1, reinterpret_cast<sockaddr *>(&address), &bytes);
}

int main(int argc, char **argv) {
  const int which = argc > 1 ? std::atoi(argv[1]) : 0;
  const auto bytes = [&](int one) { return which == one ? 116U : 16U; };
  Point point;
  sockaddr_in address{};
  address.sin_family = AF_INET;
  int sum = reads(point, bytes(1));
  writes(point, bytes(2));
  sum += point.sum(bytes(3));
  sum += steps(point, bytes(4) - 1);
  sum += binds(address, bytes(5));
  sum += names(bytes(6));
  // FINE: 1
  std::printf("%d\n", sum);
}

// READ: weavec: {{pointer-out-of-bounds|stack-buffer-overflow}} at {{.*}}reference-bytes.cpp:37:3: read of 116 bytes
// WRITE: weavec: pointer-out-of-bounds at {{.*}}reference-bytes.cpp:41:3: write of 116 bytes
// SELF: weavec: pointer-out-of-bounds at {{.*}}reference-bytes.cpp:30:5: read of 116 bytes
// STEP: weavec: pointer-out-of-bounds at {{.*}}reference-bytes.cpp:44:10: read of 1 bytes
// BIND: weavec: {{pointer-out-of-bounds|stack-buffer-overflow}} at {{.*}}reference-bytes.cpp:47:10: read of 116 bytes
// NAME: weavec: {{pointer-out-of-bounds|stack-buffer-overflow}} at {{.*}}reference-bytes.cpp:51:10: write of 116 bytes
