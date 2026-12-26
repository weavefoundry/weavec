// A thread for each connection (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
struct server { pthread_mutex_t lock; pthread_cond_t idle; int active; int served; };
struct client { struct server *server; int fd; };
static void *serve(void *arg) {
  struct client *c = arg; char buf[64]; ssize_t n;
  while ((n = read(c->fd, buf, sizeof buf)) > 0) { for (ssize_t i = 0; i < n; i++) if (buf[i] >= 'a' && buf[i] <= 'z') buf[i] -= 32; if (write(c->fd, buf, (size_t)n) != n) break; }
  close(c->fd);
  struct server *s = c->server; free(c);
  pthread_mutex_lock(&s->lock); s->served++; if (--s->active == 0) pthread_cond_signal(&s->idle); pthread_mutex_unlock(&s->lock);
  return NULL;
}
static int accept_one(struct server *s, int fd) {
  struct client *c = malloc(sizeof *c); if (!c) { close(fd); return -1; }
  c->server = s; c->fd = fd;
  pthread_mutex_lock(&s->lock); s->active++; pthread_mutex_unlock(&s->lock);
  pthread_t t;
  if (pthread_create(&t, NULL, serve, c)) { pthread_mutex_lock(&s->lock); s->active--; pthread_mutex_unlock(&s->lock); close(fd); free(c); return -1; }
  pthread_detach(t); return 0;
}
int main(void) {
  static struct server s = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0 };
  for (int i = 0; i < 3; i++) {
    int sv[2]; if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv)) return 1;
    if (accept_one(&s, sv[1])) { close(sv[0]); continue; }
    char out[16] = {0}; if (write(sv[0], "ping", 4) != 4) return 1; ssize_t n = read(sv[0], out, sizeof out - 1); close(sv[0]);
    printf("%zd %s\n", n, out);
  }
  pthread_mutex_lock(&s.lock); while (s.active) pthread_cond_wait(&s.idle, &s.lock); printf("%d\n", s.served); pthread_mutex_unlock(&s.lock);
}
