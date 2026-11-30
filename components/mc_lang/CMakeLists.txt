# L3: languages. Built-in German/English tables, language packs (texts read
# through a source from the package service), the stored choice.
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_lang.c" "src/mc_lang_text.c"
                         INCLUDE_DIRS "include"
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_mem mc_settings)
else()
  add_library(mc_lang STATIC src/mc_lang.c src/mc_lang_text.c)
  target_include_directories(mc_lang PUBLIC include)
  target_link_libraries(mc_lang PUBLIC mc_base PRIVATE mc_mem mc_settings)
endif()
