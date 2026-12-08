# Build Ecc for the host. Its output is C++ compiled by the EE toolchain.
set(PS2_ECC_EXECUTABLE "" CACHE FILEPATH "Path to a native Serious Engine Ecc")
if(PS2_ECC_EXECUTABLE)
  if(NOT EXISTS "${PS2_ECC_EXECUTABLE}")
    message(FATAL_ERROR "PS2_ECC_EXECUTABLE does not exist: ${PS2_ECC_EXECUTABLE}")
  endif()
  set(ecc "${PS2_ECC_EXECUTABLE}")
elseif(CMAKE_HOST_UNIX)
  find_program(PS2_HOST_CXX NAMES c++ g++ clang++ NO_CMAKE_FIND_ROOT_PATH)
  if(PS2_HOST_CXX)
    set(ecc "${CMAKE_CURRENT_BINARY_DIR}/ecc")
    set(ecc_parser "${SOURCES}/dreamcast/ecc")
    add_custom_command(
      OUTPUT "${ecc}"
      COMMAND "${PS2_HOST_CXX}" -std=gnu++14 -O1 -DPLATFORM_UNIX=1
              "-I${SOURCES}" "-I${ecc_parser}" -o "${ecc}"
              "${SOURCES}/Ecc/Main.cpp" "${ecc_parser}/Parser.cpp" "${ecc_parser}/Scanner.cpp"
      DEPENDS "${SOURCES}/Ecc/Main.cpp" "${SOURCES}/Ecc/StdH.h"
              "${ecc_parser}/Parser.cpp" "${ecc_parser}/Ecc/Parser.h" "${ecc_parser}/Scanner.cpp"
      COMMENT "Building the host entity compiler"
      VERBATIM
    )
  endif()
endif()

if(NOT ecc)
  return()
endif()

include("${SOURCES}/dreamcast/SourceLists.cmake")
set(PS2_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${PS2_GENERATED_DIR}")

set(entity_outputs)
foreach(stem IN LISTS ENTITY_STEMS)
  get_filename_component(stem_dir "${stem}" DIRECTORY)
  set(source "${SOURCES}/${stem}.es")
  set(generated "${PS2_GENERATED_DIR}/${stem}")
  add_custom_command(
    OUTPUT "${generated}.cpp" "${generated}.h" "${generated}_tables.h"
    MAIN_DEPENDENCY "${source}"
    DEPENDS "${ecc}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${PS2_GENERATED_DIR}/${stem_dir}"
    COMMAND "${CMAKE_COMMAND}" -E copy "${source}" "${generated}.es"
    COMMAND "${ecc}" "${stem}.es"
    WORKING_DIRECTORY "${PS2_GENERATED_DIR}"
    COMMENT "Ecc ${stem}.es"
    VERBATIM
  )
  list(APPEND entity_outputs "${generated}.cpp" "${generated}.h" "${generated}_tables.h")
endforeach()

add_custom_target(ps2-entities DEPENDS ${entity_outputs})
