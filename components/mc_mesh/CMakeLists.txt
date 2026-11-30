# L3: MeshCore node on the radio service (identity, contacts, messages).
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_mesh.cpp" "src/mesh_node.cpp" "mesh_texts.c"
                         INCLUDE_DIRS "include"
                         PRIV_INCLUDE_DIRS "src" "."
                         REQUIRES mc_base
                         PRIV_REQUIRES mc_lang mc_meshcore mc_radio mc_clock mc_fs mc_mem mc_notify mc_settings mc_tasks)
else()
  add_library(mc_mesh STATIC src/mc_mesh.cpp src/mesh_node.cpp mesh_texts.c)
  target_include_directories(mc_mesh PUBLIC include PRIVATE src .)
  target_link_libraries(mc_mesh PUBLIC mc_base PRIVATE mc_lang mc_meshcore mc_radio mc_clock mc_fs mc_mem mc_notify mc_settings mc_tasks)
  set_target_properties(mc_mesh PROPERTIES CXX_STANDARD 17)
endif()
