# Refresh on every build, even when runtime_probe.cpp did not change.
execute_process(COMMAND git rev-parse --short=10 HEAD
  WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}"
  OUTPUT_VARIABLE revision OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT revision)
  set(revision "unknown")
else()
  execute_process(COMMAND git diff --quiet HEAD -- ps2 SamTFE
    WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/.." RESULT_VARIABLE modified)
  if(modified)
    string(APPEND revision "-dirty")
  endif()
endif()
file(WRITE "${OUTPUT}.tmp" "#define PS2_BUILD_ID \"${VERSION} git=${revision}\"\n")
configure_file("${OUTPUT}.tmp" "${OUTPUT}" COPYONLY)
