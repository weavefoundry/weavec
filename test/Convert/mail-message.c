// A tree of mail parts: folded headers, boundaries, and two decoders.
// RUN: %convert %s
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct header {
  char *name;
  char *value;
  struct header *next;
};

struct part {
  struct header *headers;
  char *body;
  size_t body_length;
  struct part *children;
  struct part *next;
};

struct buffer {
  char *data;
  size_t length;
  size_t capacity;
};

static bool buffer_add(struct buffer *b, const char *data, size_t length) {
  if (b->length + length + 1 > b->capacity) {
    size_t capacity = b->capacity ? b->capacity : 32;
    while (capacity < b->length + length + 1)
      capacity *= 2;
    char *grown = realloc(b->data, capacity);
    if (!grown)
      return false;
    b->data = grown;
    b->capacity = capacity;
  }
  memcpy(b->data + b->length, data, length);
  b->length += length;
  b->data[b->length] = '\0';
  return true;
}

static char *buffer_take(struct buffer *b) {
  char *data = b->data ? b->data : calloc(1, 1);
  *b = (struct buffer){0};
  return data;
}

static char *slice(const char *from, const char *to) {
  size_t n = (size_t)(to - from);
  char *copy = malloc(n + 1);
  if (!copy)
    return NULL;
  memcpy(copy, from, n);
  copy[n] = '\0';
  return copy;
}

static void headers_free(struct header *h) {
  while (h) {
    struct header *next = h->next;
    free(h->name);
    free(h->value);
    free(h);
    h = next;
  }
}

static void part_free(struct part *p) {
  while (p) {
    struct part *next = p->next;
    part_free(p->children);
    headers_free(p->headers);
    free(p->body);
    free(p);
    p = next;
  }
}

static const char *line_end(const char *at, const char *end) {
  while (at < end && *at != '\n')
    at++;
  return at;
}

static bool is_blank(const char *from, const char *to) {
  return from == to || (to - from == 1 && *from == '\r');
}

static const char *parse_headers(struct part *part, const char *at,
                                 const char *end) {
  struct header **tail = &part->headers;
  while (*tail)
    tail = &(*tail)->next;
  while (at < end) {
    const char *stop = line_end(at, end);
    if (is_blank(at, stop))
      return stop < end ? stop + 1 : stop;
    const char *colon = memchr(at, ':', (size_t)(stop - at));
    if (!colon)
      return NULL;
    struct buffer value = {0};
    const char *from = colon + 1;
    for (;;) {
      while (from < stop && (*from == ' ' || *from == '\t'))
        from++;
      const char *to = stop;
      while (to > from && isspace((unsigned char)to[-1]))
        to--;
      if (value.length)
        buffer_add(&value, " ", 1);
      buffer_add(&value, from, (size_t)(to - from));
      if (stop == end || stop + 1 == end || (stop[1] != ' ' && stop[1] != '\t'))
        break;
      from = stop + 1;
      stop = line_end(from, end);
    }
    struct header *h = malloc(sizeof *h);
    if (!h) {
      free(value.data);
      return NULL;
    }
    h->name = slice(at, colon);
    h->value = buffer_take(&value);
    h->next = NULL;
    *tail = h;
    tail = &h->next;
    at = stop < end ? stop + 1 : stop;
  }
  return at;
}

static bool same_name(const char *a, const char *b) {
  while (*a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b)) {
    a++;
    b++;
  }
  return *a == '\0' && *b == '\0';
}

static const char *part_header(const struct part *part, const char *name) {
  for (const struct header *h = part->headers; h; h = h->next)
    if (same_name(h->name, name))
      return h->value;
  return NULL;
}

static char *header_parameter(const char *value, const char *name) {
  size_t length = strlen(name);
  for (const char *at = strchr(value, ';'); at; at = strchr(at, ';')) {
    at++;
    while (*at == ' ')
      at++;
    if (strncmp(at, name, length) != 0 || at[length] != '=')
      continue;
    at += length + 1;
    if (*at == '"') {
      const char *close = strchr(at + 1, '"');
      return close ? slice(at + 1, close) : NULL;
    }
    return slice(at, at + strcspn(at, "; "));
  }
  return NULL;
}

static struct part *parse_part(const char *at, const char *end);

static struct part *parse_children(const char *at, const char *end,
                                   const char *boundary) {
  struct part *first = NULL;
  struct part **tail = &first;
  size_t length = strlen(boundary);
  const char *from = NULL;
  while (at < end) {
    const char *stop = line_end(at, end);
    size_t size = (size_t)(stop - at);
    if (size >= length + 2 && at[0] == '-' && at[1] == '-' &&
        memcmp(at + 2, boundary, length) == 0) {
      if (from) {
        struct part *child = parse_part(from, at > from ? at - 1 : at);
        if (!child) {
          part_free(first);
          return NULL;
        }
        *tail = child;
        tail = &child->next;
      }
      from = stop < end ? stop + 1 : stop;
      if (size >= length + 4 && at[length + 2] == '-' && at[length + 3] == '-')
        break;
    }
    at = stop < end ? stop + 1 : stop;
  }
  return first;
}

static int hex_digit(int c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  c = toupper(c);
  return c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static bool decode_quoted(struct buffer *out, const char *at, const char *end) {
  while (at < end) {
    if (*at != '=') {
      if (!buffer_add(out, at++, 1))
        return false;
      continue;
    }
    if (end - at >= 2 && at[1] == '\n') {
      at += 2;
      continue;
    }
    if (end - at < 3 || hex_digit(at[1]) < 0 || hex_digit(at[2]) < 0)
      return false;
    char c = (char)(hex_digit(at[1]) * 16 + hex_digit(at[2]));
    if (!buffer_add(out, &c, 1))
      return false;
    at += 3;
  }
  return true;
}

static bool decode_base64(struct buffer *out, const char *at, const char *end) {
  static const char digits[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  uint32_t bits = 0;
  int count = 0;
  for (; at < end && *at != '='; at++) {
    if (isspace((unsigned char)*at))
      continue;
    const char *digit = strchr(digits, *at);
    if (!digit || *at == '\0')
      return false;
    bits = bits << 6 | (uint32_t)(digit - digits);
    count += 6;
    if (count >= 8) {
      count -= 8;
      char c = (char)(bits >> count & 0xff);
      if (!buffer_add(out, &c, 1))
        return false;
    }
  }
  return true;
}

static struct part *parse_part(const char *at, const char *end) {
  struct part *part = calloc(1, sizeof *part);
  if (!part)
    return NULL;
  at = parse_headers(part, at, end);
  if (!at) {
    part_free(part);
    return NULL;
  }
  const char *type = part_header(part, "Content-Type");
  if (type && strncmp(type, "multipart/", 10) == 0) {
    char *boundary = header_parameter(type, "boundary");
    if (boundary)
      part->children = parse_children(at, end, boundary);
    free(boundary);
    return part;
  }
  const char *encoding = part_header(part, "Content-Transfer-Encoding");
  struct buffer body = {0};
  bool fine;
  if (encoding && same_name(encoding, "base64"))
    fine = decode_base64(&body, at, end);
  else if (encoding && same_name(encoding, "quoted-printable"))
    fine = decode_quoted(&body, at, end);
  else
    fine = buffer_add(&body, at, (size_t)(end - at));
  if (!fine) {
    free(body.data);
    part_free(part);
    return NULL;
  }
  part->body_length = body.length;
  part->body = buffer_take(&body);
  return part;
}

static void show(const struct part *part, int depth) {
  for (; part; part = part->next) {
    const char *type = part_header(part, "Content-Type");
    char *name = type ? header_parameter(type, "name") : NULL;
    printf("%*s%.*s", depth * 2, "", type ? (int)strcspn(type, ";") : 10,
           type ? type : "text/plain");
    if (name)
      printf(" '%s'", name);
    if (part->body)
      printf(" %zu bytes: %s", part->body_length, part->body);
    puts("");
    free(name);
    show(part->children, depth + 1);
  }
}

int main(void) {
  static const char mail[] =
      "Subject: hello\n"
      "  world \n"
      "Received: a\nreceived: b\n"
      "Content-Type: multipart/mixed; boundary=\"XX\"\n"
      "\n"
      "preamble\n"
      "--XX\n"
      "\n"
      "plain text\n"
      "--XX\n"
      "Content-Type: multipart/alternative; charset=utf-8; boundary=yy\n"
      "\n"
      "--yy\n"
      "Content-Type: text/html\n"
      "Content-Transfer-Encoding: quoted-printable\n"
      "\n"
      "a=3Db=\nc\n"
      "--yy--\n"
      "--XX\n"
      "Content-Type: image/png; name=dot.png\n"
      "Content-Transfer-Encoding: BASE64\n"
      "\n"
      "aGVs\nbG8h\n"
      "--XX--\n"
      "epilogue\n";
  struct part *message = parse_part(mail, mail + strlen(mail));
  if (!message)
    return 1;
  printf("subject '%s'\n", part_header(message, "subject"));
  int received = 0;
  for (const struct header *h = message->headers; h; h = h->next)
    received += same_name(h->name, "received");
  printf("received %d\n", received);
  show(message, 0);
  part_free(message);
  static const char bad[] = "Content-Transfer-Encoding: base64\n\n!!!";
  message = parse_part(bad, bad + strlen(bad));
  printf("%s\n", message ? "parsed" : "bad message");
  part_free(message);
}
