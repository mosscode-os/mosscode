# ESP-IDF project for the M5Stack PaperMono (ESP32-S3).
# Host build for tests: see host/CMakeLists.txt.
cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/apps ${CMAKE_CURRENT_LIST_DIR}/third_party/lvgl
    ${CMAKE_CURRENT_LIST_DIR}/third_party/freeinkbook
    ${CMAKE_CURRENT_LIST_DIR}/third_party/wamr/build-scripts/esp-idf)
# WAMR thread manager: wasm_runtime_terminate() also stops apps in loops
# without OS calls (read by the WAMR component, see host/CMakeLists.txt).
set(WAMR_BUILD_THREAD_MGR 1)
# Only build what main pulls in, plus components that only bring config
# options (PSRAM, coredump), so sdkconfig.defaults takes effect.
set(COMPONENTS main esp_psram espcoredump)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(mosscode)
