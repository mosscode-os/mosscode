# L5: WebAssembly app host. Runs sandboxed apps in WAMR and maps their imports
# to the gate.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_wasm.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base mc_gate
                         PRIV_REQUIRES mc_mem wamr)
else()
  add_library(mc_wasm STATIC src/mc_wasm.c)
  target_include_directories(mc_wasm PUBLIC include)
  target_link_libraries(mc_wasm PUBLIC mc_base mc_gate PRIVATE mc_mem vmlib)
endif()
