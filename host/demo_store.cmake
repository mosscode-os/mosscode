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
