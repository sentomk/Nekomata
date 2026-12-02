add_library(neko_backend_android STATIC android.cpp interpose.cpp local_module.cpp)
add_library(nekomata::backends::android ALIAS neko_backend_android)
target_include_directories(neko_backend_android PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(neko_backend_android PUBLIC neko_runtime
  PRIVATE neko_wasm_candidate neko_protocol neko_base_c ${CMAKE_DL_LIBS})
nekomata_apply_warnings(neko_backend_android)
nekomata_apply_clang_tidy(neko_backend_android)
