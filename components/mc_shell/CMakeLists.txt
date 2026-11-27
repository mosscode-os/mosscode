# L5: shell. Built-in app list and launcher, status bar, home screen.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_shell.c" "src/mc_shell_ui.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base mc_gate
                         PRIV_REQUIRES mc_tasks mc_notify mc_display lvgl)
else()
  add_library(mc_shell STATIC src/mc_shell.c src/mc_shell_ui.c)
  target_include_directories(mc_shell PUBLIC include)
  target_link_libraries(mc_shell PUBLIC mc_base mc_gate PRIVATE mc_tasks mc_notify mc_display lvgl)
endif()
