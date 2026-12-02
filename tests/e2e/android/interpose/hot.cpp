// The reloaded translation unit. Each generation is this file compiled with
// another GENERATION, standing in for an edit.
#include "hot.hpp"

#ifndef GENERATION
#define GENERATION 0
#endif

namespace hot {

int generation() {
  return GENERATION;
}

int counter::tick() {
  value_ += GENERATION == 0 ? 1 : GENERATION * 100;
  return value_;
}

square::square(int length) : side(length) {}

int square::area() const {
  return scale(side, side) + GENERATION * 1000;
}

session_state& session_state::instance() {
  static session_state value;
  return value;
}

int record_event() {
  return registry::instance().count += GENERATION == 0 ? 1 : 10;
}

shape* make_square(int side) {
  return new square(side);
}

void* registry_address() {
  return &registry::instance();
}

} // namespace hot
