# Host build: OS core with host ports, unit tests and the boot sequence on the PC.
#   cmake -S host -B build-host && cmake --build build-host && ctest --test-dir build-host
cmake_minimum_required(VERSION 3.16)
project(mosscode_host C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -Werror)

get_filename_component(MC_ROOT ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)
file(STRINGS ${MC_ROOT}/version.txt MC_OS_VERSION LIMIT_COUNT 1)
# Re-run CMake when the version changes.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${MC_ROOT}/version.txt)

# LVGL (submodule third_party/lvgl, config third_party/lv_conf.h). Third-party
# code: built without our warning flags.
file(GLOB_RECURSE LVGL_SRCS ${MC_ROOT}/third_party/lvgl/src/*.c)
add_library(lvgl STATIC ${LVGL_SRCS})
target_include_directories(lvgl SYSTEM PUBLIC ${MC_ROOT}/third_party/lvgl ${MC_ROOT}/third_party)
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)
target_compile_options(lvgl PRIVATE -w)

foreach(c mc_base mc_fonts mc_mem mc_tasks mc_settings mc_display mc_notify mc_clock mc_frontlight mc_gate mc_shell)
  add_subdirectory(${MC_ROOT}/components/${c} ${c})
endforeach()
foreach(a app_hello app_settings app_clock app_notes)
  add_subdirectory(${MC_ROOT}/apps/${a} ${a})
endforeach()

add_executable(mc_host_boot ${MC_ROOT}/main/boot.c host_main.c)
target_include_directories(mc_host_boot PRIVATE ${MC_ROOT}/main)
target_compile_definitions(mc_host_boot PRIVATE MC_OS_VERSION="${MC_OS_VERSION}")
target_link_libraries(mc_host_boot PRIVATE mc_shell mc_gate mc_notify mc_clock mc_frontlight mc_display mc_settings mc_tasks mc_mem mc_base app_hello app_settings app_clock app_notes)

enable_testing()
add_executable(mc_tests
  ${MC_ROOT}/test/host/test_main.c
  ${MC_ROOT}/test/host/test_base.c
  ${MC_ROOT}/test/host/test_caps.c
  ${MC_ROOT}/test/host/test_mem.c
  ${MC_ROOT}/test/host/test_settings.c
  ${MC_ROOT}/test/host/test_tasks.c
  ${MC_ROOT}/test/host/test_display.c
  ${MC_ROOT}/test/host/test_notify.c
  ${MC_ROOT}/test/host/test_shell.c
  ${MC_ROOT}/test/host/test_services.c
  ${MC_ROOT}/test/host/test_gate.c)
target_include_directories(mc_tests PRIVATE ${MC_ROOT}/test/host)
target_link_libraries(mc_tests PRIVATE mc_shell mc_gate mc_notify mc_clock mc_frontlight mc_display mc_settings mc_tasks mc_mem mc_base app_hello app_settings app_clock app_notes)
add_test(NAME unit COMMAND mc_tests)
add_test(NAME host_boot COMMAND mc_host_boot)

# Simulator: SDL window as E-paper panel.
option(MC_BUILD_SIM "Build the SDL2 simulator" ON)
if(MC_BUILD_SIM)
  find_package(SDL2 REQUIRED)
  add_executable(mc_sim ${MC_ROOT}/sim/sim_main.c ${MC_ROOT}/sim/sdl_panel.c ${MC_ROOT}/main/boot.c)
  target_include_directories(mc_sim PRIVATE ${MC_ROOT}/main ${MC_ROOT}/sim)
  target_compile_definitions(mc_sim PRIVATE MC_OS_VERSION="${MC_OS_VERSION}")
  target_link_libraries(mc_sim PRIVATE mc_shell mc_gate mc_notify mc_clock mc_frontlight mc_display mc_settings mc_tasks mc_mem mc_base app_hello app_settings app_clock app_notes SDL2::SDL2)
  add_test(NAME sim_demo COMMAND mc_sim --demo --headless)
endif()
