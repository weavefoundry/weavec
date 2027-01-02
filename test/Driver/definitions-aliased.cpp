// RFC 0068 amendment 14: a class that a file only declares, as WEAVEC_ALIASED,
// is one there; the link compares its definition.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && %weavec_cxx -std=c++20 -fweavec-safe -c a.cpp b.cpp
// RUN: cd %t && not %weavec_cxx a.o b.o -o x 2>&1 | FileCheck %s
// RUN: cd %t && %weavec_cxx -std=c++20 -fweavec-safe -DSAYS=WEAVEC_ALIASED -c b.cpp
// RUN: cd %t && %weavec_cxx a.o b.o -o x && ./x
// CHECK-NOT: 'Panel'
// CHECK: error: 'Window' is declared WEAVEC_ALIASED, and its definition does not say so [weavec-safe:definition-mismatch]
// CHECK-NEXT: a.cpp:2:22: note: declared here
// CHECK-NEXT: b.cpp:5:12: note: defined here: write WEAVEC_ALIASED before its name, or remove it from the declaration
// CHECK-NOT: 'Panel'
//--- a.cpp
#include <weavec.h>
class WEAVEC_ALIASED Window;
class WEAVEC_ALIASED Panel;
int width(const Window &window);
int height(const Panel &panel);
struct Event {
  Window &window;
  int x = 0;
};
int shown(Event &event, const Panel &panel) {
  const auto later = [&event] { return width(event.window) + event.x; };
  return height(panel) + later();
}
//--- b.cpp
#include <weavec.h>
#ifndef SAYS
#define SAYS
#endif
class SAYS Window {
public:
  int width = 0;
};
class WEAVEC_ALIASED Widget {
public:
  int height = 0;
};
class Panel : public Widget {};
struct Event {
  Window &window;
  int x = 0;
};
int width(const Window &window) { return window.width; }
int height(const Panel &panel) { return panel.height; }
int shown(Event &event, const Panel &panel);
int main() {
  Window window;
  const Panel panel;
  Event event{window, 0};
  return shown(event, panel);
}
