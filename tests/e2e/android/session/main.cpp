extern "C" int run_reload_test(const char* device_root);

int main(int argc, char** argv) {
  return argc == 2 ? run_reload_test(argv[1]) : 2;
}
