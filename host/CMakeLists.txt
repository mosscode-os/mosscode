# Host build: OS core with host ports, unit tests and the boot sequence on the PC.
#   cmake -S host -B build-host && cmake --build build-host && ctest --test-dir build-host
cmake_minimum_required(VERSION 3.16)
project(mosscode_host C CXX ASM)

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

find_package(Threads REQUIRED)

# WAMR (submodule third_party/wamr): fast interpreter, no AOT/JIT/WASI.
# Bound checks in software, so sanitizers and signal handlers do not clash.
set(WAMR_ROOT_DIR ${MC_ROOT}/third_party/wamr)
set(WAMR_BUILD_PLATFORM linux)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
  set(WAMR_BUILD_TARGET AARCH64)
else()
  set(WAMR_BUILD_TARGET X86_64)
endif()
set(WAMR_BUILD_INTERP 1)
set(WAMR_BUILD_FAST_INTERP 1)
set(WAMR_BUILD_AOT 0)
set(WAMR_BUILD_JIT 0)
set(WAMR_BUILD_FAST_JIT 0)
set(WAMR_BUILD_LIBC_BUILTIN 0)
set(WAMR_BUILD_LIBC_WASI 0)
set(WAMR_BUILD_LIB_PTHREAD 0)
# Thread manager: lets wasm_runtime_terminate() stop loops that never call
# the OS (the interpreter checks the flag on every branch).
set(WAMR_BUILD_THREAD_MGR 1)
set(WAMR_BUILD_MULTI_MODULE 0)
set(WAMR_BUILD_SIMD 0)
set(WAMR_BUILD_REF_TYPES 0)
set(WAMR_DISABLE_HW_BOUND_CHECK 1)
set(WAMR_DISABLE_STACK_HW_BOUND_CHECK 1)
include(${WAMR_ROOT_DIR}/build-scripts/runtime_lib.cmake)
add_library(vmlib STATIC ${WAMR_RUNTIME_LIB_SOURCE})
target_compile_options(vmlib PRIVATE -w -fno-sanitize=all)
target_link_libraries(vmlib PUBLIC m Threads::Threads)

foreach(c mc_base mc_ndef mc_crypto mc_spore mc_meshcore mc_fonts mc_mem mc_tasks mc_settings mc_lang mc_kbd mc_fs mc_net mc_ota mc_alarm mc_power mc_radio mc_nfc mc_mesh mc_mtastic mc_display mc_notify mc_clock mc_frontlight mc_crash mc_gate mc_shell mc_wasm mc_pkg)
  add_subdirectory(${MC_ROOT}/components/${c} ${c})
endforeach()
add_subdirectory(${MC_ROOT}/third_party/freeinkbook freeinkbook)
foreach(a app_hello app_settings app_clock app_notes app_store app_meshcore app_meshtastic app_diag app_reader app_nfc)
  add_subdirectory(${MC_ROOT}/apps/${a} ${a})
endforeach()

# Everything the boot sequence links (apps first, base last).
set(MC_OS_LIBS app_hello app_settings app_clock app_notes app_store app_meshcore app_meshtastic app_diag app_reader app_nfc mc_pkg mc_wasm mc_shell mc_gate mc_notify
    mc_clock mc_frontlight mc_crash mc_display mc_power mc_alarm mc_mesh mc_mtastic mc_radio mc_nfc mc_ndef mc_ota mc_net mc_fs mc_lang mc_kbd mc_settings mc_tasks mc_mem mc_spore mc_crypto mc_base)

add_executable(mc_host_boot ${MC_ROOT}/main/boot.c ${MC_ROOT}/main/boot_texts.c host_main.c)
target_include_directories(mc_host_boot PRIVATE ${MC_ROOT}/main)
target_compile_definitions(mc_host_boot PRIVATE MC_OS_VERSION="${MC_OS_VERSION}")
target_link_libraries(mc_host_boot PRIVATE ${MC_OS_LIBS})

# spore: package tool (same format code as the OS).
add_executable(spore ${MC_ROOT}/tools/spore/spore.c)
target_link_libraries(spore PRIVATE mc_spore mc_gate mc_lang mc_kbd mc_crypto mc_base)

enable_testing()
add_executable(mc_tests
  ${MC_ROOT}/test/host/test_main.c
  ${MC_ROOT}/test/host/test_base.c
  ${MC_ROOT}/test/host/test_caps.c
  ${MC_ROOT}/test/host/test_mem.c
  ${MC_ROOT}/test/host/test_settings.c
  ${MC_ROOT}/test/host/test_lang.c
  ${MC_ROOT}/test/host/test_kbd.c
  ${MC_ROOT}/test/lang/test_texts.c
  ${MC_ROOT}/test/host/test_tasks.c
  ${MC_ROOT}/test/host/test_display.c
  ${MC_ROOT}/test/host/test_notify.c
  ${MC_ROOT}/test/host/test_shell.c
  ${MC_ROOT}/test/host/test_services.c
  ${MC_ROOT}/test/host/test_crash.c
  ${MC_ROOT}/test/host/test_gate.c
  ${MC_ROOT}/test/host/test_json.c
  ${MC_ROOT}/test/host/test_crypto.c
  ${MC_ROOT}/test/host/test_spore.c
  ${MC_ROOT}/test/host/test_fs.c
  ${MC_ROOT}/test/host/test_pkg.c
  ${MC_ROOT}/test/host/test_pkg_util.c
  ${MC_ROOT}/test/host/test_power.c
  ${MC_ROOT}/test/host/test_alarm.c
  ${MC_ROOT}/test/host/test_mesh.cpp
  ${MC_ROOT}/test/host/test_mtastic.c
  ${MC_ROOT}/test/host/test_nfc.c
  ${MC_ROOT}/test/host/test_net.c)
target_include_directories(mc_tests PRIVATE ${MC_ROOT}/test/host ${MC_ROOT}/test/lang ${MC_ROOT}/components/mc_mesh/src ${MC_ROOT}/components/mc_mtastic/src
                           ${MC_ROOT}/components/mc_shell/src)
target_link_libraries(mc_tests PRIVATE mc_meshcore mc_fonts)
target_compile_definitions(mc_tests PRIVATE MC_TEST_LANG_DIR="${MC_ROOT}/test/lang")
set_target_properties(mc_tests PROPERTIES CXX_STANDARD 17)
target_link_libraries(mc_tests PRIVATE ${MC_OS_LIBS})
add_test(NAME unit COMMAND mc_tests)
add_test(NAME host_boot COMMAND mc_host_boot)

# Simulator: SDL window as E-paper panel.
option(MC_BUILD_SIM "Build the SDL2 simulator" ON)
if(MC_BUILD_SIM)
  find_package(SDL2 REQUIRED)
  add_executable(mc_sim ${MC_ROOT}/sim/sim_main.c ${MC_ROOT}/sim/sdl_panel.c ${MC_ROOT}/sim/sim_radio.c
                 ${MC_ROOT}/sim/sim_nfc.c ${MC_ROOT}/main/boot.c ${MC_ROOT}/main/boot_texts.c)
  target_include_directories(mc_sim PRIVATE ${MC_ROOT}/main ${MC_ROOT}/sim)
  target_compile_definitions(mc_sim PRIVATE MC_OS_VERSION="${MC_OS_VERSION}")
  target_link_libraries(mc_sim PRIVATE ${MC_OS_LIBS} mc_fonts SDL2::SDL2)
  # A MeshCore partner for the simulator on the same simulated radio.
  add_executable(mc_mesh_echo ${MC_ROOT}/sim/mesh_echo.c ${MC_ROOT}/sim/sim_radio.c)
  target_include_directories(mc_mesh_echo PRIVATE ${MC_ROOT}/sim)
  target_link_libraries(mc_mesh_echo PRIVATE mc_mesh mc_radio mc_clock mc_settings mc_tasks mc_base)
  # ... and a Meshtastic partner.
  add_executable(mc_mt_echo ${MC_ROOT}/sim/mt_echo.c ${MC_ROOT}/sim/sim_radio.c)
  target_include_directories(mc_mt_echo PRIVATE ${MC_ROOT}/sim)
  target_link_libraries(mc_mt_echo PRIVATE mc_mtastic mc_radio mc_clock mc_settings mc_tasks mc_base)

  # Demo store on a simulated card: the counter, in a catalog signed with a
  # key made in the build directory (never in the repo).
  set(MC_DEMO_SD ${CMAKE_BINARY_DIR}/demo-sd)
  set(MC_DEMO_KEY ${CMAKE_BINARY_DIR}/demo-catalog.key)
  add_custom_command(OUTPUT ${MC_DEMO_SD}/store/index.json
    COMMAND ${CMAKE_COMMAND} -DSPORE=$<TARGET_FILE:spore> -DKEY=${MC_DEMO_KEY} -DSD=${MC_DEMO_SD}
            -DAPPS=${MC_ROOT}/test/store -DBOOKS=${MC_ROOT}/test/books -P ${MC_ROOT}/host/demo_store.cmake
    DEPENDS spore ${MC_ROOT}/host/demo_store.cmake ${MC_ROOT}/test/store/counter/app.json
            ${MC_ROOT}/test/store/counter/app.wasm ${MC_ROOT}/test/store/radiolog/app.json
            ${MC_ROOT}/test/store/radiolog/app.wasm ${MC_ROOT}/test/store/namebadge/app.json
            ${MC_ROOT}/test/store/namebadge/app.wasm ${MC_ROOT}/test/store/namebadge/assets/citizen.bin
            ${MC_ROOT}/test/store/namebadge/assets/fonts.bin ${MC_ROOT}/test/store/namebadge/assets/strings.txt
            ${MC_ROOT}/test/store/counter/assets/strings.txt
            ${MC_ROOT}/test/store/radiolog/assets/strings.txt ${MC_ROOT}/test/store/lang-pl/app.json
            ${MC_ROOT}/test/store/lang-pl/assets/strings.txt ${MC_ROOT}/test/store/lang-pl/assets/font-20.bin
            ${MC_ROOT}/test/store/kbd-pl/app.json ${MC_ROOT}/test/store/kbd-pl/assets/layout.txt
            "${MC_ROOT}/test/books/Vom Moos.txt" "${MC_ROOT}/test/books/Flechten und Moose.epub")
  add_custom_target(demo_store ALL DEPENDS ${MC_DEMO_SD}/store/index.json)
  add_test(NAME sim_demo COMMAND ${CMAKE_COMMAND} -DSIM=$<TARGET_FILE:mc_sim> -DECHO=$<TARGET_FILE:mc_mesh_echo> -DMT_ECHO=$<TARGET_FILE:mc_mt_echo> -DSD=${MC_DEMO_SD}
           -DKEY=${MC_DEMO_KEY}.pub -P ${MC_ROOT}/host/run_demo.cmake)
endif()

# Sandbox tests: small WebAssembly modules, built with clang if it has the
# wasm32 target (test/wasm).
find_program(MC_CLANG clang)
if(MC_CLANG)
  file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/wasm)
  set(MC_WASM_TEST_SRCS)
  foreach(t sandbox trap bad_str big ignore_quit imports spin kv_collision)
    set(max_mem 65536)
    if(t STREQUAL "big")
      set(max_mem 1048576)
    endif()
    set(wasm ${CMAKE_BINARY_DIR}/wasm/${t}.wasm)
    add_custom_command(OUTPUT ${wasm}
      COMMAND ${MC_CLANG} --target=wasm32 -O2 -nostdlib -ffreestanding
              -Wl,--no-entry -Wl,--export=app_main -Wl,--initial-memory=65536
              -Wl,--max-memory=${max_mem} -Wl,-z,stack-size=8192 -o ${wasm} ${MC_ROOT}/test/wasm/${t}.c
      DEPENDS ${MC_ROOT}/test/wasm/${t}.c ${MC_ROOT}/test/wasm/imports.h)
    add_custom_command(OUTPUT ${wasm}.c
      COMMAND ${CMAKE_COMMAND} -DIN=${wasm} -DOUT=${wasm}.c -DNAME=test_wasm_${t} -P ${MC_ROOT}/test/wasm/embed.cmake
      DEPENDS ${wasm} ${MC_ROOT}/test/wasm/embed.cmake)
    list(APPEND MC_WASM_TEST_SRCS ${wasm}.c)
  endforeach()
  target_sources(mc_tests PRIVATE ${MC_WASM_TEST_SRCS} ${MC_ROOT}/test/host/test_wasm.c)
  target_compile_definitions(mc_tests PRIVATE MC_TEST_WASM=1)
else()
  message(STATUS "clang not found: WebAssembly sandbox tests skipped")
endif()
