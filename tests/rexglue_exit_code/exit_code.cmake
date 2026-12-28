execute_process(
  COMMAND ${TOOL} ${ARGS}
  RESULT_VARIABLE code
  OUTPUT_QUIET ERROR_QUIET
)
if (NOT code STREQUAL EXPECTED)
  message(FATAL_ERROR "rexglue ${ARGS} ended with ${code}, expected ${EXPECTED}")
endif ()
