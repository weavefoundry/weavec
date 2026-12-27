// RFC 0053, amendment 117: a call that is given one member of an object ends
// what another call returned out of the object only if the member may own that.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

struct Row {
  int value = 0;
};
struct Log {
  std::vector<std::string> lines;
};
struct App {
  std::vector<Row> rows;
  Log log;
};
Row &find(App &app, int id);
std::string_view name_of(App &app, int id);
void write(Log &log, Row &row);
void add(std::vector<Row> &rows);

int logged(App &app) {
  Row &row = find(app, 1);
  write(app.log, row);
  return row.value;
}
int through_pointer(App &app, void (*note)(Log &)) {
  Row &row = find(app, 1);
  note(app.log);
  return row.value;
}
int grown(App &app) {
  Row &row = find(app, 1);
  add(app.rows);
  return row.value; // expected-error {{'row' was taken from 'app.rows' before the call to 'add'}}
}
// The lines are characters, as the name is.
std::size_t named(App &app, Row &row) {
  const std::string_view name = name_of(app, 1);
  write(app.log, row);
  return name.size(); // expected-error {{'name' was taken from 'app.log' before the call to 'write'}}
}

struct First {
  std::vector<Row>::iterator at;
};
First first(App &app);
int at_iterator(App &app) {
  const First one = first(app);
  write(app.log, *one.at);
  return one.at->value;
}

// An object behind a reference to its base may be any derived class.
struct Shape {
  virtual ~Shape() = default;
  int width = 0;
};
struct Drawing {
  std::vector<Row> rows;
  std::unique_ptr<Shape> top;
};
Row &row_of(Drawing &drawing);
void draw(Shape &shape);
int drawn(Drawing &drawing) {
  Row &row = row_of(drawing);
  if (drawing.top != nullptr)
    draw(*drawing.top);
  return row.value; // expected-error {{'row' was taken from 'drawing.top' before the call to 'draw'}}
}

class Server {
public:
  Row &find(int id);
  int tick() {
    Row &row = find(1);
    log_.lines.emplace_back("tick");
    write(log_, row);
    ++row.value;
    rows_.clear();
    return row.value; // expected-error {{'row' points into 'rows_', which 'clear' may have changed}}
  }

private:
  std::vector<Row> rows_;
  Log log_;
};
