# nekomata — CMake adapter for managed hot-reload groups.
#
# nekomata_add_reload_unit(<name> SOURCES <source>...)
#
#   One coherent compile configuration for a set of hot sources. Units are
#   not independently publishable; they belong to exactly one group.
#
# nekomata_add_reload_group(<name> SOURCES <source>... [GROUP_ID <id>])
# nekomata_add_reload_group(<name> UNITS <unit>...     [GROUP_ID <id>])
#
# Creates:
#   <name>         For SOURCES: an OBJECT library carrying the hot-flag
#                  contract and the embedded descriptor. For UNITS: an
#                  INTERFACE library injecting every member unit's objects
#                  and the descriptor into its direct consumer.
#                  On Emscripten and Android, both forms are INTERFACE libraries carrying
#                  only generated host registration, never the hot objects.
#                  ABI_ID, ENTRIES and MANIFEST_URL (Android: MANIFEST_PATH) define the host contract;
#                  OFFER_ROOT selects the publication directory.
#                  EXPORT_HEADER and EXPORT_NAMESPACE let the adapter generate
#                  the side-module descriptor from declared application functions.
#   <name>_reload  rebuilds changed inputs through the native graph and
#                  publishes one complete immutable generation.
#
# nekomata_add_reload_group(<name> MODE INTERPOSE HOST_TARGET <library>
#                           SOURCES <source>... | UNITS <unit>...
#                           [EXPECTED_REDIRECTS_FILE <file>])
#
#   Android only. Link <name> into <library>; <name>_reload recompiles the
#   members, links them into a module against the existing <library> file and
#   publishes a `nekomata-android-interpose` offer naming its build ID. The
#   application observes it with neko::android::create_interpose_backend.
#
# The same native compile edges feed the baseline link and publication: the
# rule depends on `$<TARGET_OBJECTS:...>` for every member unit, so there is
# no second copy of compile commands to drift. Interpose groups add one
# generation copy per unit that takes the unit's settings through generator
# expressions, so reloading never relinks the host.

function(nekomata_add_reload_unit name)
  cmake_parse_arguments(ARG "" "" "SOURCES" ${ARGN})
  if(ARG_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "nekomata_add_reload_unit(${name}): unknown arguments "
      "${ARG_UNPARSED_ARGUMENTS}")
  endif()
  if(NOT ARG_SOURCES)
    message(FATAL_ERROR "nekomata_add_reload_unit(${name}): SOURCES is required")
  endif()
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    message(FATAL_ERROR "nekomata_add_reload_unit(${name}): ${CMAKE_CXX_COMPILER_ID} is not "
      "supported; the hot-flag contract needs Clang or GCC")
  endif()

  add_library(${name} OBJECT ${ARG_SOURCES})
  if(ANDROID)
    set_target_properties(${name} PROPERTIES POSITION_INDEPENDENT_CODE ON
      CXX_VISIBILITY_PRESET hidden C_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
  else()
    target_compile_options(${name} PRIVATE
      -O0 -fno-pie -fno-pic -fno-exceptions -fno-asynchronous-unwind-tables)
    set_target_properties(${name} PROPERTIES POSITION_INDEPENDENT_CODE OFF)
  endif()
  # The group discovers each unit's sources and declaration directory to
  # compute logical member keys and aggregate publication objects.
  set_property(TARGET ${name} PROPERTY NEKOMATA_SOURCES ${ARG_SOURCES})
  set_property(TARGET ${name} PROPERTY NEKOMATA_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
endfunction()

function(_nekomata_cpp_string output value)
  if(value MATCHES "[\r\n]" OR value MATCHES "\\$<")
    message(FATAL_ERROR "Module registration strings must not contain newlines or generator expressions")
  endif()
  string(REPLACE "\\" "\\\\" value "${value}")
  string(REPLACE "\"" "\\\"" value "${value}")
  set(${output} "\"${value}\"" PARENT_SCOPE)
endfunction()

# Interpose groups (Android only) redirect the host library's own entries.
# Runs in the scope of nekomata_add_reload_group and reads its variables.
#
# Each member unit compiles twice from the same sources and settings: the
# baseline objects, which reach the host through the <name> target, and a
# generation copy, which the reload target links into a module against the
# host's existing file. Building <name>_reload therefore never relinks the
# host, whose build ID must keep matching the installed one.
macro(_nekomata_add_interpose_group)
  if(NOT ARG_MODE STREQUAL "INTERPOSE")
    message(FATAL_ERROR "nekomata_add_reload_group(${name}): MODE must be INTERPOSE")
  endif()
  if(NOT module_platform STREQUAL "android")
    message(FATAL_ERROR "nekomata_add_reload_group(${name}): MODE INTERPOSE applies to Android "
      "reload groups only")
  endif()
  if(ARG_ABI_ID OR ARG_ENTRIES OR ARG_PLT_HEADER OR ARG_EXPORT_HEADER OR ARG_EXPORT_NAMESPACE)
    message(FATAL_ERROR "nekomata_add_reload_group(${name}): MODE INTERPOSE discovers entries "
      "and identifies the host by its build ID; ABI_ID, ENTRIES, PLT_HEADER, EXPORT_HEADER and "
      "EXPORT_NAMESPACE do not apply")
  endif()
  if(NOT ARG_HOST_TARGET OR NOT TARGET ${ARG_HOST_TARGET})
    message(FATAL_ERROR "nekomata_add_reload_group(${name}): MODE INTERPOSE requires "
      "HOST_TARGET naming the shared library whose entries are redirected")
  endif()
  get_target_property(host_type ${ARG_HOST_TARGET} TYPE)
  get_target_property(host_visibility ${ARG_HOST_TARGET} CXX_VISIBILITY_PRESET)
  get_target_property(host_inlines_hidden ${ARG_HOST_TARGET} VISIBILITY_INLINES_HIDDEN)
  if(NOT host_type STREQUAL "SHARED_LIBRARY")
    message(FATAL_ERROR "nekomata_add_reload_group(${name}): HOST_TARGET must be a shared library")
  endif()
  if((host_visibility AND NOT host_visibility STREQUAL "default") OR host_inlines_hidden)
    message(FATAL_ERROR "nekomata_add_reload_group(${name}): HOST_TARGET must export its "
      "symbols with default visibility, inline functions included")
  endif()

  set(interpose_dir "${CMAKE_BINARY_DIR}/nekomata-android/${name}")
  if(ARG_OFFER_ROOT)
    set(offer_root "${ARG_OFFER_ROOT}")
  else()
    set(offer_root "${interpose_dir}")
  endif()

  add_library(${name}_module MODULE)
  foreach(unit IN LISTS member_units)
    set_target_properties(${unit} PROPERTIES POSITION_INDEPENDENT_CODE ON
      CXX_VISIBILITY_PRESET default C_VISIBILITY_PRESET default VISIBILITY_INLINES_HIDDEN OFF)
    # The host entries a generation replaces come from these objects.
    target_compile_options(${unit} PRIVATE -fpatchable-function-entry=4)
    target_sources(${name} INTERFACE $<TARGET_OBJECTS:${unit}>)
    target_link_libraries(${name} INTERFACE ${unit})

    get_target_property(unit_sources ${unit} NEKOMATA_SOURCES)
    get_target_property(unit_dir ${unit} NEKOMATA_SOURCE_DIR)
    set(generation_sources "")
    foreach(source IN LISTS unit_sources)
      cmake_path(ABSOLUTE_PATH source NORMALIZE BASE_DIRECTORY "${unit_dir}")
      list(APPEND generation_sources "${source}")
    endforeach()
    add_library(${unit}_neko_generation OBJECT ${generation_sources})
    set_target_properties(${unit}_neko_generation PROPERTIES POSITION_INDEPENDENT_CODE ON
      CXX_VISIBILITY_PRESET default C_VISIBILITY_PRESET default VISIBILITY_INLINES_HIDDEN OFF)
    target_compile_options(${unit}_neko_generation PRIVATE
      $<TARGET_PROPERTY:${unit},COMPILE_OPTIONS>)
    target_compile_definitions(${unit}_neko_generation PRIVATE
      $<TARGET_PROPERTY:${unit},COMPILE_DEFINITIONS>)
    target_include_directories(${unit}_neko_generation PRIVATE
      $<TARGET_PROPERTY:${unit},INCLUDE_DIRECTORIES>)
    target_link_libraries(${unit}_neko_generation PRIVATE $<TARGET_PROPERTY:${unit},LINK_LIBRARIES>)
    target_link_libraries(${name}_module PRIVATE ${unit}_neko_generation)
  endforeach()

  # The host keeps a build ID; generations name it and link against its
  # file without depending on its target.
  target_link_options(${ARG_HOST_TARGET} PRIVATE -Wl,--build-id=sha1)
  target_link_options(${name}_module PRIVATE
    "-L$<TARGET_LINKER_FILE_DIR:${ARG_HOST_TARGET}>"
    "-l:$<TARGET_LINKER_FILE_NAME:${ARG_HOST_TARGET}>")

  set(expected_request "")
  set(expected_dep "")
  if(DEFINED ARG_EXPECTED_REDIRECTS_FILE)
    cmake_path(ABSOLUTE_PATH ARG_EXPECTED_REDIRECTS_FILE NORMALIZE OUTPUT_VARIABLE expected_dep)
    set(expected_request "--expected-redirects\n${expected_dep}\n")
  endif()
  # A preview reads the already-built baseline; it must not relink the host.
  add_custom_target(${name}_preview
    COMMAND ${neko_publisher_executable} android-interpose --preview
      --host "$<TARGET_FILE_DIR:${ARG_HOST_TARGET}>/$<TARGET_FILE_NAME:${ARG_HOST_TARGET}>"
      --module "$<TARGET_FILE:${name}_module>"
    DEPENDS ${neko_publisher_executable} ${name}_module
    VERBATIM)
  set(module_request "${interpose_dir}/publish_$<CONFIG>.request")
  file(GENERATE OUTPUT "${module_request}" CONTENT
    "nekomata-publisher-request/1\n--root\n${offer_root}\n--key\n${publication_key}\n--group\n${group_id}\n--host\n$<TARGET_FILE:${ARG_HOST_TARGET}>\n--module\n$<TARGET_FILE:${name}_module>\n${expected_request}")
  set(module_stamp "${interpose_dir}/$<CONFIG>.reload.stamp")
  add_custom_command(
    OUTPUT "${module_stamp}"
    COMMAND ${neko_publisher_executable} android-interpose --request "${module_request}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${interpose_dir}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${module_stamp}"
    DEPENDS ${neko_publisher_executable} ${expected_dep} "${module_request}" "$<TARGET_FILE:${name}_module>"
    VERBATIM)
  add_custom_target(${name}_reload DEPENDS "${module_stamp}")
  add_dependencies(${name}_reload ${name}_module)
endmacro()

function(nekomata_add_reload_group name)
  cmake_parse_arguments(ARG ""
    "GROUP_ID;ABI_ID;OFFER_ROOT;MANIFEST_URL;MANIFEST_PATH;PLT_HEADER;EXPORT_HEADER;EXPORT_NAMESPACE;MODE;HOST_TARGET;EXPECTED_REDIRECTS_FILE"
    "SOURCES;UNITS;ENTRIES" ${ARGN})
  if(ARG_UNPARSED_ARGUMENTS)
    message(FATAL_ERROR "nekomata_add_reload_group(${name}): unknown arguments "
      "${ARG_UNPARSED_ARGUMENTS}")
  endif()
  if("EXPECTED_REDIRECTS_FILE" IN_LIST ARG_KEYWORDS_MISSING_VALUES OR
      (DEFINED ARG_EXPECTED_REDIRECTS_FILE AND NOT ARG_MODE STREQUAL "INTERPOSE"))
    message(FATAL_ERROR "EXPECTED_REDIRECTS_FILE requires a file and MODE INTERPOSE")
  endif()
  if(ARG_SOURCES AND ARG_UNITS)
    message(FATAL_ERROR "nekomata_add_reload_group(${name}): SOURCES and UNITS are exclusive")
  endif()
  if(NOT ARG_SOURCES AND NOT ARG_UNITS)
    message(FATAL_ERROR "nekomata_add_reload_group(${name}): SOURCES or UNITS is required")
  endif()
  set(module_platform "")
  if(ANDROID)
    if(NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
      message(FATAL_ERROR "Android reload groups require arm64-v8a")
    endif()
    if(NOT NEKOMATA_PUBLISHER_EXECUTABLE)
      message(FATAL_ERROR "Android reload groups require a native NEKOMATA_PUBLISHER_EXECUTABLE")
    endif()
    # Interpose groups name their manifests at runtime, so the path is optional.
    if((NOT ARG_MANIFEST_PATH AND NOT ARG_MODE) OR IS_ABSOLUTE "${ARG_MANIFEST_PATH}" OR
        ARG_MANIFEST_PATH MATCHES "(^|/)[.][.](/|$)" OR ARG_MANIFEST_URL)
      message(FATAL_ERROR "Android reload groups require MANIFEST_PATH relative to the device module root")
    endif()
    set(module_platform android)
  elseif(ARG_MANIFEST_PATH)
    message(FATAL_ERROR "MANIFEST_PATH applies to Android reload groups only")
  elseif(CMAKE_SYSTEM_NAME STREQUAL "Emscripten")
    set(module_platform wasm)
  endif()
  if(DEFINED NEKOMATA_PUBLISHER_EXECUTABLE)
    set(neko_publisher_executable "${NEKOMATA_PUBLISHER_EXECUTABLE}")
  else()
    if(NOT TARGET neko_publisher AND NOT TARGET nekomata::host_publisher)
      message(FATAL_ERROR "nekomata_add_reload_group(${name}): the private host publisher "
        "executable is not available; the adapter needs the Nekomata build tree, an "
        "installed nekomata package, or NEKOMATA_PUBLISHER_EXECUTABLE")
    endif()
    if(TARGET neko_publisher)
      set(neko_publisher_executable "$<TARGET_FILE:neko_publisher>")
    else()
      set(neko_publisher_executable "$<TARGET_FILE:nekomata::host_publisher>")
    endif()
  endif()

  # Resolve the group identity.
  if(ARG_GROUP_ID)
    set(group_id "${ARG_GROUP_ID}")
  else()
    file(RELATIVE_PATH group_dir "${CMAKE_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
    set(group_id "//${group_dir}:${name}")
  endif()
  if(group_id MATCHES "[\\\\\"]")
    message(FATAL_ERROR "nekomata_add_reload_group(${name}): group IDs must not contain "
      "backslashes or quotes")
  endif()

  # Collect and validate the member units.
  # SOURCES form creates its own internal unit; UNITS form validates that
  # every unit was declared by nekomata_add_reload_unit.
  if(ARG_SOURCES)
    if(module_platform)
      nekomata_add_reload_unit(${name}_neko_unit SOURCES ${ARG_SOURCES})
      set(member_units "${name}_neko_unit")
    else()
      nekomata_add_reload_unit(${name} SOURCES ${ARG_SOURCES})
      set(member_units "${name}")
    endif()
  else()
    foreach(unit IN LISTS ARG_UNITS)
      if(NOT TARGET ${unit})
        message(FATAL_ERROR "nekomata_add_reload_group(${name}): unit '${unit}' does not exist")
      endif()
      get_target_property(unit_sources ${unit} NEKOMATA_SOURCES)
      if(NOT unit_sources)
        message(FATAL_ERROR "nekomata_add_reload_group(${name}): '${unit}' was not declared by "
          "nekomata_add_reload_unit")
      endif()
    endforeach()
    set(member_units "${ARG_UNITS}")
  endif()

  # Create the group target.
  # Side-module groups carry host registration.
  if(module_platform)
    add_library(${name} INTERFACE)
  elseif(ARG_UNITS)
    add_library(${name} INTERFACE)
    set(all_object_genex "")
    foreach(unit IN LISTS member_units)
      list(APPEND all_object_genex "$<TARGET_OBJECTS:${unit}>")
    endforeach()
    # Interface sources carry the objects; interface link libraries carry
    # the units' usage requirements (include paths, defines) to consumers.
    target_sources(${name} INTERFACE ${all_object_genex})
    target_link_libraries(${name} INTERFACE ${member_units})
  endif()

  # Compute the compatibility fingerprint.
  set(fingerprint "${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}-"
    "${CMAKE_CXX_STANDARD}-${name}")
  foreach(unit IN LISTS member_units)
    get_target_property(unit_sources ${unit} NEKOMATA_SOURCES)
    list(APPEND fingerprint ";${unit}:${unit_sources}")
  endforeach()
  string(SHA256 compat_digest "${fingerprint}")
  string(SUBSTRING "${compat_digest}" 0 12 compat12)
  set(publication_key "${name}-${compat12}-$<CONFIG>")
  if(ARG_MODE OR ARG_HOST_TARGET)
    _nekomata_add_interpose_group()
    return()
  endif()

  if(module_platform)
    if(NOT ARG_ABI_ID)
      message(FATAL_ERROR "nekomata_add_reload_group(${name}): ${CMAKE_SYSTEM_NAME} groups require "
        "ABI_ID; entry signatures and the persistent state layout are application knowledge")
    endif()
    if(NOT ARG_ENTRIES)
      message(FATAL_ERROR "nekomata_add_reload_group(${name}): ${CMAKE_SYSTEM_NAME} groups require "
        "ENTRIES naming the module's exported entry order")
    endif()
    if(module_platform STREQUAL "wasm" AND NOT ARG_MANIFEST_URL)
      message(FATAL_ERROR "nekomata_add_reload_group(${name}): ${CMAKE_SYSTEM_NAME} groups require MANIFEST_URL naming the served manifest")
    endif()
    if(ARG_OFFER_ROOT)
      set(offer_root "${ARG_OFFER_ROOT}")
    else()
      set(offer_root "${CMAKE_BINARY_DIR}/nekomata-${module_platform}/${name}")
    endif()

    if(module_platform STREQUAL "wasm")
      # SIDE_MODULE is also needed at compile time to retain the descriptor.
      # Release main modules do not provide the stack-overflow handler.
      set(module_compile_flags -std=c++20 -O0 -g -Wall -Wextra -Werror -fno-exceptions -fno-rtti
        -sSIDE_MODULE=2 -fPIC -fvisibility=hidden)
      set(wasm_link_flags -std=c++20 -O0 -g -Wall -Wextra -Werror -fno-exceptions -fno-rtti
        -sSTACK_OVERFLOW_CHECK=0 -sSIDE_MODULE=1)
      set(manifest_location "${ARG_MANIFEST_URL}")
    else()
      set(module_compile_flags -fvisibility=hidden)
      set(manifest_location "${ARG_MANIFEST_PATH}")
    endif()

    if(module_platform STREQUAL "wasm")
      set(wasm_objects "")
      set(wasm_depends "")
      foreach(unit IN LISTS member_units)
        target_compile_options(${unit} PRIVATE ${module_compile_flags})
        # Side modules relocate at instantiation: the units must compile as
        # position-independent code.
        set_property(TARGET ${unit} PROPERTY POSITION_INDEPENDENT_CODE ON)
        list(APPEND wasm_objects "$<TARGET_OBJECTS:${unit}>")
        list(APPEND wasm_depends "${unit}")
      endforeach()
    endif()

    set(module_dir "${CMAKE_BINARY_DIR}/nekomata-${module_platform}/${name}")
    _nekomata_cpp_string(cpp_group "${group_id}")
    _nekomata_cpp_string(cpp_url "${manifest_location}")
    _nekomata_cpp_string(cpp_abi "${ARG_ABI_ID}")
    set(cpp_entries "")
    foreach(entry IN LISTS ARG_ENTRIES)
      _nekomata_cpp_string(cpp_entry "${entry}")
      string(APPEND cpp_entries "${cpp_entry},\n")
    endforeach()
    # PLT_HEADER names an application header defining one typed
    # neko::wasm::plt_slot plus a forwarding trampoline per entry. Compiling
    # it into this generated TU places the trampolines in the main module, so
    # ordinary call sites reach fresh generations without application-side
    # indirection; the slots register themselves with the backend.
    if(ARG_PLT_HEADER)
      cmake_path(ABSOLUTE_PATH ARG_PLT_HEADER NORMALIZE
        BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" OUTPUT_VARIABLE plt_header)
      if(NOT EXISTS "${plt_header}")
        message(FATAL_ERROR "nekomata_add_reload_group(${name}): PLT_HEADER "
          "\"${ARG_PLT_HEADER}\" does not exist")
      endif()
      if(plt_header MATCHES "[\\\\\"\r\n]")
        message(FATAL_ERROR "nekomata_add_reload_group(${name}): PLT_HEADER path "
          "must not contain backslashes, quotes, or newlines")
      endif()
      set(cpp_plt_include "#include \"${plt_header}\"")
    else()
      set(cpp_plt_include "")
    endif()

    set(registration_tu "${module_dir}/registration.cpp")
    file(GENERATE OUTPUT "${registration_tu}" CONTENT
"// Generated by the build adapter; application code does not register groups.
#include <neko/detail/wasm_registration.hpp>
${cpp_plt_include}
namespace {
constexpr std::string_view entries[] = { ${cpp_entries} };
constexpr neko::wasm::detail::group_record initial_record{${cpp_group}, ${cpp_url}, ${cpp_abi}, entries};
neko::wasm::detail::group_record record = initial_record;
// Register before ordinary application global constructors can create a session.
__attribute__((constructor(101))) void install_registration() {
  neko::wasm::detail::register_group(record);
}
}
")
    target_sources(${name} INTERFACE "${registration_tu}")

    if(ARG_EXPORT_NAMESPACE AND NOT ARG_EXPORT_HEADER)
      message(FATAL_ERROR "nekomata_add_reload_group(${name}): EXPORT_NAMESPACE requires EXPORT_HEADER")
    endif()
    if(ARG_EXPORT_HEADER)
      cmake_path(ABSOLUTE_PATH ARG_EXPORT_HEADER NORMALIZE
        BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" OUTPUT_VARIABLE export_header)
      if(NOT EXISTS "${export_header}")
        message(FATAL_ERROR "nekomata_add_reload_group(${name}): EXPORT_HEADER "
          "\"${ARG_EXPORT_HEADER}\" does not exist")
      endif()
      if(export_header MATCHES "[\\\\\"\r\n]")
        message(FATAL_ERROR "nekomata_add_reload_group(${name}): EXPORT_HEADER path "
          "must not contain backslashes, quotes, or newlines")
      endif()
      if(ARG_EXPORT_NAMESPACE AND NOT ARG_EXPORT_NAMESPACE MATCHES
          "^[A-Za-z_][A-Za-z_0-9]*(::[A-Za-z_][A-Za-z_0-9]*)*$")
        message(FATAL_ERROR "nekomata_add_reload_group(${name}): EXPORT_NAMESPACE "
          "must be a C++ namespace")
      endif()
      list(LENGTH ARG_ENTRIES export_entry_count)
      set(cpp_export_entries "")
      foreach(entry IN LISTS ARG_ENTRIES)
        if(NOT entry MATCHES "^[A-Za-z_][A-Za-z_0-9]*$")
          message(FATAL_ERROR "nekomata_add_reload_group(${name}): generated descriptor "
            "requires C++ identifier entry names")
        endif()
        _nekomata_cpp_string(cpp_entry "${entry}")
        if(ARG_EXPORT_NAMESPACE)
          set(cpp_symbol "${ARG_EXPORT_NAMESPACE}::${entry}")
        else()
          set(cpp_symbol "${entry}")
        endif()
        string(APPEND cpp_export_entries
          "{${cpp_entry}, reinterpret_cast<neko::wasm::module_function>(&${cpp_symbol})},\n")
      endforeach()
      set(descriptor_tu "${module_dir}/descriptor.cpp")
      file(GENERATE OUTPUT "${descriptor_tu}" CONTENT
"// Generated by the build adapter; application code only defines functions.
#include <neko/detail/wasm_module_descriptor.hpp>
#include \"${export_header}\"
namespace {
const neko::wasm::module_entry entries[] = { ${cpp_export_entries} };
const neko::wasm::module_descriptor descriptor{
    {neko::wasm::module_interface_version, sizeof(neko::wasm::module_descriptor)},
    ${cpp_abi}, ${export_entry_count}, entries};
}
extern \"C\" __attribute__((visibility(\"default\")))
const neko::wasm::module_header* neko_${module_platform}_descriptor() {
  return &descriptor.header;
}
")
      add_library(${name}_neko_descriptor OBJECT "${descriptor_tu}")
      target_link_libraries(${name}_neko_descriptor PRIVATE nekomata::neko)
      target_compile_options(${name}_neko_descriptor PRIVATE ${module_compile_flags})
      set_property(TARGET ${name}_neko_descriptor PROPERTY POSITION_INDEPENDENT_CODE ON)
      if(module_platform STREQUAL "android")
        target_link_libraries(${name}_neko_descriptor PRIVATE ${member_units})
      else()
        list(APPEND wasm_objects "$<TARGET_OBJECTS:${name}_neko_descriptor>")
        list(APPEND wasm_depends "${name}_neko_descriptor")
      endif()
    endif()

    if(module_platform STREQUAL "android")
      add_library(${name}_module MODULE)
      target_link_libraries(${name}_module PRIVATE ${member_units})
      if(ARG_EXPORT_HEADER)
        target_sources(${name}_module PRIVATE $<TARGET_OBJECTS:${name}_neko_descriptor>)
      endif()
      set(module_file "$<TARGET_FILE:${name}_module>")
    else()
      set(module_file "${module_dir}/module.wasm")
      add_custom_command(
        OUTPUT "${module_file}"
        COMMAND "${CMAKE_CXX_COMPILER}" ${wasm_link_flags} ${wasm_objects} -o "${module_file}"
        DEPENDS ${wasm_objects} ${wasm_depends}
        VERBATIM)
      add_custom_target(${name}_module DEPENDS "${module_file}")
    endif()

    set(module_request "${module_dir}/publish_$<CONFIG>.request")
    string(CONCAT module_request_content
      "nekomata-publisher-request/1\n"
      "--root\n${offer_root}\n"
      "--key\n${publication_key}\n"
      "--group\n${group_id}\n"
      "--abi\n${ARG_ABI_ID}\n"
      "--module\n${module_file}\n")
    foreach(entry IN LISTS ARG_ENTRIES)
      if(entry MATCHES "[\r\n]")
        message(FATAL_ERROR "nekomata_add_reload_group(${name}): entry names must not contain "
          "newlines")
      endif()
      string(APPEND module_request_content "--entry\n${entry}\n")
    endforeach()
    file(GENERATE OUTPUT "${module_request}" CONTENT "${module_request_content}")

    set(module_stamp "${module_dir}/$<CONFIG>.reload.stamp")
    add_custom_command(
      OUTPUT "${module_stamp}"
      COMMAND ${neko_publisher_executable} ${module_platform} --request "${module_request}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${module_dir}"
      COMMAND "${CMAKE_COMMAND}" -E touch "${module_stamp}"
      DEPENDS ${neko_publisher_executable} "${module_request}" "${module_file}"
      VERBATIM)
    add_custom_target(${name}_reload DEPENDS "${module_stamp}")
    # The target-level edge makes the Unix Makefiles generator rebuild the
    # objects at all, mirroring the native publication wiring.
    add_dependencies(${name}_reload ${name}_module)
    return()
  endif()

  if(ARG_MANIFEST_URL)
    message(FATAL_ERROR "nekomata_add_reload_group(${name}): MANIFEST_URL applies to Emscripten groups only")
  endif()
  if(ARG_ENTRIES)
    message(FATAL_ERROR "nekomata_add_reload_group(${name}): ENTRIES applies to Emscripten "
      "groups only")
  endif()
  if(ARG_EXPORT_HEADER OR ARG_EXPORT_NAMESPACE)
    message(FATAL_ERROR "nekomata_add_reload_group(${name}): EXPORT_HEADER and "
      "EXPORT_NAMESPACE apply to Emscripten groups only")
  endif()
  set(compat_id "cmake:${compat_digest}-$<CONFIG>")
  set(abi_id "elf-${CMAKE_SYSTEM_PROCESSOR}-patch-v1")
  if(ARG_ABI_ID)
    set(abi_id "${ARG_ABI_ID}")
  endif()
  set(generation_root "${CMAKE_BINARY_DIR}/nekomata")

  # Build member keys and the request-file arguments.
  # Iterate every unit's sources in declaration order to build the ordered
  # member list the descriptor and manifest require.
  set(member_keys "")
  set(request_member_arguments "")
  set(descriptor_member_arguments "")
  set(publication_objects "")
  set(publication_depends "")
  foreach(unit IN LISTS member_units)
    get_target_property(unit_sources ${unit} NEKOMATA_SOURCES)
    get_target_property(unit_dir ${unit} NEKOMATA_SOURCE_DIR)
    foreach(source IN LISTS unit_sources)
      cmake_path(ABSOLUTE_PATH source NORMALIZE BASE_DIRECTORY "${unit_dir}")
      file(RELATIVE_PATH member_key "${unit_dir}" "${source}")
      if(member_key MATCHES "^\\..")
        set(member_key "${source}")
      endif()
      if(member_key MATCHES "[\\\\\"]")
        message(FATAL_ERROR "nekomata_add_reload_group(${name}): member key '${member_key}' "
          "must not contain backslashes or quotes")
      endif()
      if(source MATCHES "[\r\n]")
        message(FATAL_ERROR "nekomata_add_reload_group(${name}): source paths must not "
          "contain newlines")
      endif()
      list(APPEND member_keys "${member_key}")
      string(APPEND descriptor_member_arguments
        "--member\n${member_key}\n")
      string(APPEND request_member_arguments
        "--member\n${member_key}\n${source}\n-O0 hot contract $<CONFIG>\n")
    endforeach()
    list(APPEND publication_objects "$<TARGET_OBJECTS:${unit}>")
    list(APPEND publication_depends "${unit}")
  endforeach()

  foreach(request_value IN ITEMS
      "${generation_root}" "${publication_key}" "${group_id}" "${compat_id}" "${abi_id}")
    if(request_value MATCHES "[\r\n]")
      message(FATAL_ERROR "nekomata_add_reload_group(${name}): request fields must not "
        "contain newlines")
    endif()
  endforeach()

  set(request_directory "${CMAKE_BINARY_DIR}/nekomata-generators/${name}")
  file(MAKE_DIRECTORY "${request_directory}")
  set(request_file "${request_directory}/publish_$<CONFIG>.request")
  string(CONCAT request_content
    "nekomata-publisher-request/1\n"
    "--root\n${generation_root}\n"
    "--key\n${publication_key}\n"
    "--group\n${group_id}\n"
    "--compat\n${compat_id}\n"
    "--abi\n${abi_id}\n")
  string(APPEND request_content
    "${request_member_arguments}--objects\n$<JOIN:${publication_objects},\n>\n")
  file(GENERATE OUTPUT "${request_file}" CONTENT "${request_content}")

  # Generate the embedded descriptor translation unit.
  set(descriptor_tu "${CMAKE_BINARY_DIR}/nekomata-generators/${name}/descriptor_$<CONFIG>.cpp")
  set(descriptor_request "${request_directory}/descriptor_$<CONFIG>.request")
  string(CONCAT descriptor_request_content
    "nekomata-publisher-request/1\n"
    "--output\n${descriptor_tu}\n"
    "--group\n${group_id}\n"
    "--key\n${publication_key}\n"
    "--compat\n${compat_id}\n"
    "--abi\n${abi_id}\n"
    "--root\n${generation_root}\n")
  string(APPEND descriptor_request_content "${descriptor_member_arguments}")
  file(GENERATE OUTPUT "${descriptor_request}" CONTENT "${descriptor_request_content}")
  add_custom_command(
    OUTPUT "${descriptor_tu}"
    COMMAND ${neko_publisher_executable} descriptor --request "${descriptor_request}"
    DEPENDS ${neko_publisher_executable} "${descriptor_request}"
    VERBATIM)
  add_library(${name}_neko_descriptor OBJECT "${descriptor_tu}")
  set_target_properties(${name}_neko_descriptor PROPERTIES POSITION_INDEPENDENT_CODE OFF)
  # Object libraries do not reliably propagate their files through another
  # target's link interface; carry them explicitly as interface sources so
  # every consumer links the descriptor without it joining the publication
  # object set.
  target_sources(${name} INTERFACE
    "$<TARGET_OBJECTS:${name}_neko_descriptor>")

  # Publish immutable generations.
  set(stamp "${generation_root}/$<CONFIG>/${name}.reload.stamp")
  add_custom_command(
    OUTPUT "${stamp}"
    COMMAND ${neko_publisher_executable} --request "${request_file}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${generation_root}/$<CONFIG>"
    COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
    DEPENDS ${neko_publisher_executable} "${request_file}" ${publication_objects}
    VERBATIM)
  add_custom_target(${name}_reload DEPENDS "${stamp}")
  # File-level dependencies decide staleness; the target-level edge is what
  # makes the Unix Makefiles generator rebuild the objects at all.
  add_dependencies(${name}_reload ${publication_depends})
endfunction()
