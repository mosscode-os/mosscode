# L3: file system owner (microSD, flash storage). Only this
# component may open files or mount volumes.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_fs.c" "src/mc_fs_app.c" "src/port_esp.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_board fatfs sdmmc esp_driver_sdmmc vfs joltwallet__littlefs)
else()
  add_library(mc_fs STATIC src/mc_fs.c src/mc_fs_app.c)
  target_include_directories(mc_fs PUBLIC include)
  target_link_libraries(mc_fs PUBLIC mc_base)
endif()
