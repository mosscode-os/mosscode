# Builds the demo store of the simulator: packs every app in APPS/<name>/
# (app.json + app.wasm) and writes a catalog signed with KEY into SD/store,
# and copies the books in BOOKS to SD/books. The key is made once per build
# directory.
if(NOT EXISTS ${KEY})
  execute_process(COMMAND ${SPORE} keygen ${KEY} OUTPUT_QUIET RESULT_VARIABLE rc)
  if(rc)
    message(FATAL_ERROR "spore keygen failed")
  endif()
endif()
file(REMOVE_RECURSE ${SD}/store)
file(MAKE_DIRECTORY ${SD}/store)
file(GLOB apps LIST_DIRECTORIES true ${APPS}/*)
set(pkgs)
foreach(dir ${apps})
  execute_process(COMMAND ${SPORE} pack ${dir} WORKING_DIRECTORY ${SD}/store OUTPUT_VARIABLE out RESULT_VARIABLE rc)
  if(rc)
    message(FATAL_ERROR "spore pack ${dir} failed")
  endif()
  string(REGEX MATCH "^[^ ]+" pkg "${out}")
  list(APPEND pkgs ${SD}/store/${pkg})
endforeach()
execute_process(COMMAND ${SPORE} index --name mosscode-demo --key ${KEY}
                        --url-base https://example.invalid/demo --out ${SD}/store ${pkgs}
                OUTPUT_QUIET RESULT_VARIABLE rc)
if(rc)
  message(FATAL_ERROR "spore index failed")
endif()
file(REMOVE_RECURSE ${SD}/books)
file(COPY ${BOOKS}/ DESTINATION ${SD}/books)

# The "network" of the demo: the same packages with a catalog whose links are
# file:// URLs (the simulator loads them like downloads), and a signed OS
# update 9.0.0 (a dummy image: only checked, never started).
get_filename_component(NET ${SD}/../demo-net ABSOLUTE)
file(REMOVE_RECURSE ${NET})
file(MAKE_DIRECTORY ${NET})
foreach(pkg ${pkgs})
  file(COPY ${pkg} DESTINATION ${NET})
endforeach()
file(GLOB netpkgs ${NET}/*.spore)
execute_process(COMMAND ${SPORE} index --name mosscode-demo --key ${KEY}
                        --url-base file://${NET} --out ${NET} ${netpkgs}
                OUTPUT_QUIET RESULT_VARIABLE rc)
if(rc)
  message(FATAL_ERROR "spore index (network) failed")
endif()
string(RANDOM LENGTH 4000 ALPHABET "0123456789abcdef" filler)
file(WRITE ${NET}/mosscode-9.0.0.bin "")
file(WRITE ${NET}/mosscode-9.0.0.hex "e9${filler}")
execute_process(COMMAND python3 -c "import sys;open(sys.argv[2],'wb').write(bytes.fromhex(open(sys.argv[1]).read()))"
                        ${NET}/mosscode-9.0.0.hex ${NET}/mosscode-9.0.0.bin RESULT_VARIABLE rc)
file(REMOVE ${NET}/mosscode-9.0.0.hex)
execute_process(COMMAND ${SPORE} os ${KEY} ${NET}/mosscode-9.0.0.bin 9.0.0 ${NET} OUTPUT_QUIET RESULT_VARIABLE rc2)
if(rc OR rc2)
  message(FATAL_ERROR "demo OS update not made")
endif()
