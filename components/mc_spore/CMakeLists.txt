# L0: app package format (ZIP container, app.json, catalog index.json),
# shared by the OS and the spore tool. Pure code, no OS resources.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_spore_zip.c" "src/mc_spore_meta.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base mc_crypto)
else()
  add_library(mc_spore STATIC src/mc_spore_zip.c src/mc_spore_meta.c)
  target_include_directories(mc_spore PUBLIC include)
  target_link_libraries(mc_spore PUBLIC mc_base mc_crypto)
endif()
