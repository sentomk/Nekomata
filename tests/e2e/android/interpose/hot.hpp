#pragma once

// A host library in miniature. `hot.cpp` is the reloaded translation unit;
// `core.cpp` holds callers that are never reloaded and reach the hot code
// directly or through a vtable, never through a slot.
namespace hot {

// Inline singleton: its object and guard are weak, exported data.
struct registry {
  int count = 0;
  static registry& instance() {
    static registry value;
    return value;
  }
};

// Weak inline helper copied into every generation.
inline int scale(int value, int factor) {
  return value * factor;
}

class counter {
public:
  int tick();

private:
  int value_ = 0;
};

struct shape {
  virtual ~shape() = default;
  virtual int area() const = 0;
};

// The key function lives in hot.cpp, so the vtable does too.
struct square : shape {
  explicit square(int side);
  int area() const override;
  int side;
};

// Non-inline singleton: its object is local to hot.cpp.
struct session_state {
  int id = 0;
  static session_state& instance();
};

int generation();
int record_event();
shape* make_square(int side);
void* registry_address();

int call_area(const shape& value);
int registry_count();
void* registry_address_from_core();

} // namespace hot
