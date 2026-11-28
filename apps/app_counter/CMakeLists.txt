# L6: counter, a WebAssembly app (built with the SDK: examples/counter).
# The .wasm is embedded as a C array; later apps come from SD or the store.
set(MC_COUNTER_C ${CMAKE_CURRENT_BINARY_DIR}/counter_wasm.c)
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
  file(READ ${CMAKE_CURRENT_LIST_DIR}/counter.wasm MC_HEX HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," MC_BYTES "${MC_HEX}")
  file(WRITE ${MC_COUNTER_C}
       "#include <stddef.h>\n#include <stdint.h>\n"
       "const uint8_t app_counter_wasm[] = {${MC_BYTES}};\n"
       "const size_t app_counter_wasm_size = sizeof(app_counter_wasm);\n")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/counter.wasm)
endif()

if(ESP_PLATFORM)
  idf_component_register(SRCS "app_counter.c" ${MC_COUNTER_C}
                         INCLUDE_DIRS "include"
                         REQUIRES mc_gate)
else()
  add_library(app_counter STATIC app_counter.c ${MC_COUNTER_C})
  target_include_directories(app_counter PUBLIC include)
  target_link_libraries(app_counter PUBLIC mc_gate)
endif()
