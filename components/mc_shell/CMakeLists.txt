# L5: shell. Built-in apps and launcher, status bar, home screen, app pages
# (implements the gate's UI operations).
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_shell.c" "src/mc_shell_ui.c" "src/mc_shell_appui.c" "src/mc_shell_canvas.c" "src/mc_art.c" "shell_texts.c"
                         INCLUDE_DIRS "include"
                         PRIV_INCLUDE_DIRS "."
                         REQUIRES mc_base mc_gate
                         PRIV_REQUIRES mc_tasks mc_notify mc_display mc_mem mc_clock mc_crash mc_power mc_alarm mc_fonts mc_lang mc_kbd lvgl)
else()
  add_library(mc_shell STATIC src/mc_shell.c src/mc_shell_ui.c src/mc_shell_appui.c src/mc_shell_canvas.c src/mc_art.c shell_texts.c)
  target_include_directories(mc_shell PUBLIC include PRIVATE .)
  target_link_libraries(mc_shell PUBLIC mc_base mc_gate PRIVATE mc_tasks mc_notify mc_display mc_mem mc_clock mc_crash mc_power mc_alarm mc_fonts mc_lang mc_kbd lvgl)
endif()
