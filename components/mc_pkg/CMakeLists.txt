# L5: package manager. Finds, checks and registers WebAssembly apps on the
# microSD card; installs signed packages from the catalog.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_pkg.c" "src/mc_pkg_store.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base mc_gate mc_spore mc_crypto
                         PRIV_REQUIRES mc_display mc_fs mc_kbd mc_lang mc_mem mc_net mc_settings)
else()
  add_library(mc_pkg STATIC src/mc_pkg.c src/mc_pkg_store.c)
  target_include_directories(mc_pkg PUBLIC include)
  target_link_libraries(mc_pkg PUBLIC mc_base mc_gate mc_spore mc_crypto PRIVATE mc_display mc_fs mc_kbd mc_lang mc_mem mc_net mc_settings)
endif()
