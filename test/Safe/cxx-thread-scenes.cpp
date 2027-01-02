// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046, amendments 68 and 69: a scene of polymorphic shapes, all of whose
// functions are 'const', beside the rows of an image that threads fill.
#include <algorithm>
#include <memory>
#include <thread>
#include <utility>
#include <vector>
#include <weavec.h>
struct Shape { virtual ~Shape() = default; virtual int hit(int) const = 0; };
class Scene { public: int trace(int i) const { return shapes_.empty() ? 0 : shapes_[0]->hit(i); } private: std::vector<std::unique_ptr<Shape>> shapes_; };
class Image { public: std::vector<std::vector<int>> &rows() { return rows_; } int w = 0; private: std::vector<std::vector<int>> rows_; };
void a1(std::vector<std::vector<int>> &rows, std::size_t part) {
  std::vector<std::jthread> workers;
  for (std::size_t begin = 0; begin < rows.size(); begin += part) { // expected-error {{'rows' is used while the thread 'workers' may be changing it [weavec-safe:thread-lent]}}
    const std::size_t end = std::min(begin + part, rows.size());
    workers.emplace_back([&rows, begin, end] { for (std::size_t y = begin; y < end; ++y) for (std::size_t x = 0; x < rows[y].size(); ++x) rows[y][x] = 1; });
  }
}
void a2(Image &image, std::size_t part) {
  auto &rows = image.rows();
  std::vector<std::jthread> workers;
  for (std::size_t begin = 0; begin < rows.size(); begin += part) { // expected-error {{'image' is used while the thread 'workers' may be changing it [weavec-safe:thread-lent]}}
    const std::size_t end = std::min(begin + part, rows.size());
    workers.emplace_back([&rows, begin, end] { for (std::size_t y = begin; y < end; ++y) for (std::size_t x = 0; x < rows[y].size(); ++x) rows[y][x] = 1; });
  }
}
void a3(const Scene &scene, std::vector<std::vector<int>> &rows, std::size_t part) {
  std::vector<std::jthread> workers;
  for (std::size_t begin = 0; begin < rows.size(); begin += part) { // expected-error {{'rows' is used while the thread 'workers' may be changing it [weavec-safe:thread-lent]}}
    const std::size_t end = std::min(begin + part, rows.size());
    workers.emplace_back([&scene, &rows, begin, end] { for (std::size_t y = begin; y < end; ++y) for (std::size_t x = 0; x < rows[y].size(); ++x) rows[y][x] = scene.trace(1); });
  }
}
void a4(const Scene &scene, std::vector<int> &row) {
  std::jthread one([&scene, &row] { row[0] = scene.trace(1); });
  int k = scene.trace(2);
  (void)k;
}
void a5(const Scene &scene, Image &image) {
  std::jthread one([&scene, &image] { image.w = scene.trace(1); });
  std::jthread two([&scene] { scene.trace(1); });
}
