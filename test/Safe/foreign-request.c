// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cxx -x c++ -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0057 amendment 26: what `ioctl` and `fcntl` do with the pointer that a
// call passes through `...` depends on the request. The library table names
// the requests that programs make on terminals, sockets and files.

#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

int columns(void) {
  struct winsize size = {0};
  return ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 ? size.ws_col : 80;
}

struct terminal {
  int fd;
  struct winsize size;
};

int resize(struct terminal *t) {
  return ioctl(t->fd, TIOCGWINSZ, &t->size) != 0 ||
         ioctl(t->fd, TIOCSWINSZ, &t->size) != 0;
}

int waiting(int fd) {
  int bytes = 0;
  if (ioctl(fd, FIONREAD, &bytes) < 0)
    return -1;
  return bytes;
}

int nonblocking(int fd) {
  int on = 1;
  return ioctl(fd, FIONBIO, &on);
}

int lock(int fd) {
  struct flock whole = {0};
  whole.l_type = F_WRLCK;
  whole.l_whence = SEEK_SET;
  return fcntl(fd, F_SETLK, &whole);
}

int flags(int fd) { return fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK); }

int session(void) { return ioctl(0, TIOCNOTTY) + ioctl(0, TIOCSCTTY, 0); }

int another_type(int fd) {
  int bytes = 0;
  return ioctl(fd, TIOCGWINSZ, &bytes); // expected-error {{a pointer is passed to 'ioctl' through '...', where no contract says what is done with it}}
}

int smaller(int fd) {
  char bytes = 0;
  return ioctl(fd, FIONREAD, &bytes); // expected-error {{a pointer is passed to 'ioctl' through '...'}}
}

int written(int fd, const struct winsize *size) {
  return ioctl(fd, TIOCSWINSZ, size) +
         ioctl(fd, TIOCGWINSZ, size); // expected-error {{a pointer is passed to 'ioctl' through '...'}}
}

int any_request(int fd, unsigned long request) {
  int value = 0;
  return ioctl(fd, request, &value); // expected-error {{a pointer is passed to 'ioctl' through '...'}}
}
