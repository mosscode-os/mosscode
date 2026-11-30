# L0: shared types, logging, locks. No OS resources.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_base.c" "src/mc_json.c" "src/mc_text.c" "src/mc_lock_esp.c"
                         INCLUDE_DIRS "include"
                         REQUIRES freertos log esp_hw_support)
else()
  find_package(Threads REQUIRED)
  add_library(mc_base STATIC src/mc_base.c src/mc_json.c src/mc_text.c src/mc_lock_host.c)
  target_include_directories(mc_base PUBLIC include)
  target_link_libraries(mc_base PUBLIC Threads::Threads)
endif()
