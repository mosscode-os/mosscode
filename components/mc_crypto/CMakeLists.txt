# L0: SHA-256, Ed25519 (Monocypher, submodule third_party/monocypher) and hex
# coding for signed catalogs and packages; AES (CTR, CCM) and X25519 for Meshtastic.
set(MC_MONOCYPHER ${CMAKE_CURRENT_LIST_DIR}/../../third_party/monocypher/src)
if(ESP_PLATFORM)
  idf_component_register(SRCS "src/mc_crypto.c" "src/mc_aes.c" "${MC_MONOCYPHER}/monocypher.c"
                              "${MC_MONOCYPHER}/optional/monocypher-ed25519.c"
                         INCLUDE_DIRS "include"
                         PRIV_INCLUDE_DIRS "${MC_MONOCYPHER}" "${MC_MONOCYPHER}/optional"
                         REQUIRES mc_base)
else()
  add_library(monocypher STATIC ${MC_MONOCYPHER}/monocypher.c ${MC_MONOCYPHER}/optional/monocypher-ed25519.c)
  target_include_directories(monocypher SYSTEM PUBLIC ${MC_MONOCYPHER} ${MC_MONOCYPHER}/optional)
  target_compile_options(monocypher PRIVATE -w)
  add_library(mc_crypto STATIC src/mc_crypto.c src/mc_aes.c)
  target_include_directories(mc_crypto PUBLIC include)
  target_link_libraries(mc_crypto PUBLIC mc_base PRIVATE monocypher)
endif()
