# Runs the simulator demo on a fresh demo card (installed apps and their
# data from an earlier run are removed; the store stays).
file(REMOVE_RECURSE ${SD}/apps ${SD}/data)
execute_process(COMMAND ${SIM} --demo --headless --sd ${SD} --catalog-key ${KEY} ${EXTRA} RESULT_VARIABLE rc)
if(rc)
  message(FATAL_ERROR "simulator demo failed (${rc})")
endif()
