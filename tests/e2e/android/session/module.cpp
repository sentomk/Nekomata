#include <neko/detail/wasm_module_descriptor.hpp>

namespace {
int advance(int* counter) {
  return *counter += STEP;
}
const neko::wasm::module_entry entries[] = {
    {"advance", reinterpret_cast<neko::wasm::module_function>(&advance)}};
const neko::wasm::module_descriptor descriptor{
    {neko::wasm::module_interface_version, sizeof(neko::wasm::module_descriptor)},
    STEP == 3 ? "incompatible" : "counter-v1",
    1,
    entries};
} // namespace
extern "C" __attribute__((visibility("default"))) const neko::wasm::module_header*
neko_android_descriptor() {
  return &descriptor.header;
}
