# The host publication primitive: consumer-side acceptance of what the
# publisher emits, plus the CLI end to end when the tool is built.
nekomata_add_unit_test(
  NAME integration.publisher
  SOURCES publisher.cpp
  PRIVATE_INCLUDES "${PROJECT_SOURCE_DIR}/src"
  LIBRARIES nekomata::neko neko_publisher_lib)

if(TARGET neko_publisher)
  find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
  add_test(NAME neko.integration.publisher.interpose_preview
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/interpose_preview.py"
      "$<TARGET_FILE:neko_publisher>")
  set_tests_properties(neko.integration.publisher.interpose_preview PROPERTIES TIMEOUT 60
    LABELS integration)
  add_test(NAME neko.integration.publisher.cli
    COMMAND "${CMAKE_COMMAND}"
      "-DPUBLISHER=$<TARGET_FILE:neko_publisher>"
      -P "${CMAKE_CURRENT_SOURCE_DIR}/publisher_cli.cmake")
  set_tests_properties(neko.integration.publisher.cli PROPERTIES TIMEOUT 60
    LABELS integration)
endif()
