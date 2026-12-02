# Runs the simulator demo on a fresh demo card (installed apps and their
# data and the stored messages of an earlier run are removed; the store
# stays), with a MeshCore and a Meshtastic echo partner on the simulated radio.
file(REMOVE_RECURSE ${SD}/apps ${SD}/data ${SD}/mesh ${SD}/mtastic)
execute_process(COMMAND sh -c "\"$0\" Echo 400 > /dev/null & pid=$!; \"$1\" Moos-Echo 400 > /dev/null & pid2=$!; shift 1; \"$@\"; rc=$?; kill $pid $pid2; exit $rc"
                        ${ECHO} ${MT_ECHO} ${SIM} --demo --headless --sd ${SD} --catalog-key ${KEY} ${EXTRA}
                RESULT_VARIABLE rc)
if(rc)
  message(FATAL_ERROR "simulator demo failed (${rc})")
endif()
