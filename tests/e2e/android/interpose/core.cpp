#include "hot.hpp"

namespace hot {

int call_area(const shape& value) {
  return value.area();
}

int registry_count() {
  return registry::instance().count;
}

void* registry_address_from_core() {
  return &registry::instance();
}

} // namespace hot
