#include "module.hpp"

#ifndef __OPTIMIZE__
#error "This fixture exercises optimized Android reload groups"
#endif

int advance(int* counter) {
  return *counter += STEP;
}
