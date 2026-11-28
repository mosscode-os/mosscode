# L0: the MeshCore library (core, chat logic) with the parts of its
# dependencies it needs: rweather Crypto (AES, SHA-256, Ed25519 key
# exchange), the Ed25519 code MeshCore brings, base64. Builds without the
# Arduino core: shim/ holds the few Arduino types the core uses.
set(TP ${CMAKE_CURRENT_LIST_DIR}/../../third_party)
set(MC_MESHCORE_SRCS
    ${CMAKE_CURRENT_LIST_DIR}/src/shim.cpp
    ${TP}/meshcore/src/Mesh.cpp
    ${TP}/meshcore/src/Dispatcher.cpp
    ${TP}/meshcore/src/Identity.cpp
    ${TP}/meshcore/src/Packet.cpp
    ${TP}/meshcore/src/Utils.cpp
    ${TP}/meshcore/src/helpers/BaseChatMesh.cpp
    ${TP}/meshcore/src/helpers/TxtDataHelpers.cpp
    ${TP}/meshcore/src/helpers/AdvertDataHelpers.cpp
    ${TP}/meshcore/src/helpers/StaticPoolPacketManager.cpp)
foreach(f AES128 AESCommon BlockCipher SHA256 SHA512 Hash Crypto Ed25519 Curve25519 BigNumberUtil)
  list(APPEND MC_MESHCORE_SRCS ${TP}/arduinolibs/libraries/Crypto/${f}.cpp)
endforeach()
file(GLOB MC_ED25519_SRCS ${TP}/meshcore/lib/ed25519/*.c)
list(APPEND MC_MESHCORE_SRCS ${MC_ED25519_SRCS})
set(MC_MESHCORE_INCS ${CMAKE_CURRENT_LIST_DIR}/shim ${TP}/meshcore/src ${TP}/meshcore/lib/ed25519
    ${TP}/arduinolibs/libraries/Crypto ${TP}/base64/src)

# Sizes that every file including the MeshCore headers must agree on.
set(MC_MESHCORE_DEFS MAX_CONTACTS=32 MAX_GROUP_CHANNELS=4 MAX_CONNECTIONS=8
    ED25519_NO_SEED) # seeds come from mc_random, not /dev/urandom

if(ESP_PLATFORM)
  idf_component_register(SRCS ${MC_MESHCORE_SRCS}
                         INCLUDE_DIRS ${MC_MESHCORE_INCS}
                         PRIV_REQUIRES mc_base)
  target_compile_options(${COMPONENT_LIB} PRIVATE -w)
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ${MC_MESHCORE_DEFS})
  # Third-party headers: their warnings are not ours (GCC ignores the -I when
  # the same directory also comes with -isystem).
  target_include_directories(${COMPONENT_LIB} SYSTEM INTERFACE ${MC_MESHCORE_INCS})
else()
  add_library(mc_meshcore STATIC ${MC_MESHCORE_SRCS})
  target_include_directories(mc_meshcore SYSTEM PUBLIC ${MC_MESHCORE_INCS})
  # -w: not our warnings. The Ed25519 code shifts negative values left
  # (defined by GCC), which UBSan would stop at.
  target_compile_options(mc_meshcore PRIVATE -w -fno-sanitize=shift-base)
  target_compile_definitions(mc_meshcore PUBLIC ${MC_MESHCORE_DEFS})
  target_link_libraries(mc_meshcore PRIVATE mc_base)
  set_target_properties(mc_meshcore PROPERTIES CXX_STANDARD 17)
endif()
