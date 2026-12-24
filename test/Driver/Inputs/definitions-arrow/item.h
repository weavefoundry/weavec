#include <memory>

struct Item {
  int value = 1;
  int get() const { return value; }
};

class Holder {
public:
  int next();
  int get() const { return item->get(); }

private:
  std::unique_ptr<Item> item = std::make_unique<Item>();
};
