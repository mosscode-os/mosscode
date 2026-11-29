# Runs the simulator demo on a fresh demo card (installed apps and their
# data and the stored messages of an earlier run are removed; the store
# stays), with a MeshCore echo partner on the simulated radio.
file(REMOVE_RECURSE ${SD}/apps ${SD}/data ${SD}/mesh)
execute_process(COMMAND sh -c "\"$0\" Echo 300 > /dev/null & pid=$!; \"$@\"; rc=$?; kill $pid; exit $rc"
                        ${ECHO} ${SIM} --demo --headless --sd ${SD} --catalog-key ${KEY} ${EXTRA}
                RESULT_VARIABLE rc)
if(rc)
  message(FATAL_ERROR "simulator demo failed (${rc})")
endif()
