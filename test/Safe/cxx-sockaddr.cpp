// A plain struct converts to the type of a parameter that the C library takes
// as so many bytes (`bind`'s address), and nowhere else (RFC 0047, amendment
// 21).
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <cstring>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>

int binds(int fd) { sockaddr_in a{}; a.sin_family = AF_INET; return ::bind(fd, reinterpret_cast<const sockaddr *>(&a), sizeof a); }
int connects(int fd, const sockaddr_un &a) { return ::connect(fd, reinterpret_cast<const sockaddr *>(&a), sizeof a); }
int names(int fd) { sockaddr_in6 a{}; socklen_t n = sizeof a; return ::getsockname(fd, (sockaddr *)&a, &n); }
int accepts(int fd) {
  sockaddr_storage a{};
  socklen_t n = sizeof a;
  if (::accept(fd, reinterpret_cast<sockaddr *>(&a), &n) < 0)
    return -1;
  sockaddr_in in{};
  std::memcpy(&in, &a, sizeof in);
  return in.sin_port;
}

// A pointer in the object, another use of the pointer, another callee, a
// `const` object written.
struct Points { int *p; int x; };
int forges(int fd) { Points p{}; return ::bind(fd, reinterpret_cast<const sockaddr *>(&p), sizeof p); } // expected-error {{a pointer is converted to a pointer to another type [weavec-safe:pointer-cast]}}
sockaddr *escapes(sockaddr_in *a) { return reinterpret_cast<sockaddr *>(a); } // expected-error {{a pointer is converted to a pointer to another type [weavec-safe:pointer-cast]}}
int mine(const sockaddr *a);
int passes(sockaddr_in a) { return mine(reinterpret_cast<const sockaddr *>(&a)); } // expected-error {{a pointer is converted to a pointer to another type [weavec-safe:pointer-cast]}}
int writes(int fd, const sockaddr_in &a, socklen_t n) { return ::getsockname(fd, (sockaddr *)&a, &n); } // expected-error {{a pointer is converted to a pointer to another type [weavec-safe:pointer-cast]}}
int reads(const sockaddr_storage &a) { return reinterpret_cast<const sockaddr_in *>(&a)->sin_port; } // expected-error {{a pointer is converted to a pointer to another type [weavec-safe:pointer-cast]}}
