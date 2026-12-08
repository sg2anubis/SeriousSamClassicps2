cmake_minimum_required(VERSION 3.16)
project(SeriousSamPS2 LANGUAGES CXX)

if(NOT EE)
  message(FATAL_ERROR "Configure with the PS2SDK EE toolchain (see ps2/README.md).")
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/../SamTFE/Sources")

add_library(Engine STATIC
  "${SOURCES}/Engine/Base/CRC.cpp"
  "${SOURCES}/Engine/Base/Lists.cpp"
)
target_include_directories(Engine PUBLIC "${SOURCES}")
target_compile_features(Engine PUBLIC cxx_std_14)
target_compile_definitions(Engine PUBLIC
  FIRST_ENCOUNTER=1
  PLATFORM_PS2=1
  PLATFORM_UNIX=1
  PRAGMA_ONCE=1
  SINGLE_THREADED=1
  STATICALLY_LINKED=1
  USE_PORTABLE_C=1
)
target_compile_options(Engine PUBLIC -fms-extensions -fno-strict-aliasing)

add_executable(serioussam-boot boot.cpp)
set_target_properties(serioussam-boot PROPERTIES SUFFIX ".elf")
target_link_libraries(serioussam-boot PRIVATE Engine -ldebug)
target_link_options(serioussam-boot PRIVATE
  "LINKER:-Map,${CMAKE_CURRENT_BINARY_DIR}/serioussam-boot.map")

add_executable(serioussam-gs-probe EXCLUDE_FROM_ALL gs_probe.cpp)
set_target_properties(serioussam-gs-probe PROPERTIES SUFFIX ".elf")
target_compile_features(serioussam-gs-probe PRIVATE cxx_std_14)
target_link_libraries(serioussam-gs-probe PRIVATE -lgskit -ldmakit -ldebug)

add_executable(serioussam-world-probe EXCLUDE_FROM_ALL world_probe.cpp)
set_target_properties(serioussam-world-probe PROPERTIES SUFFIX ".elf")
target_link_libraries(serioussam-world-probe PRIVATE Engine -ldebug)

include(EntityCodegen.cmake)
if(TARGET ps2-entities)
  add_library(ps2-room-objects OBJECT EXCLUDE_FROM_ALL
    "${SOURCES}/Engine/Base/CTString.cpp"
    "${SOURCES}/Engine/Base/Directory.cpp"
    "${SOURCES}/Engine/Base/FileName.cpp"
    "${SOURCES}/Engine/Base/Memory.cpp"
    "${SOURCES}/Engine/Base/NullSynchronization.cpp"
    "${SOURCES}/Engine/Base/Stream.cpp"
    "${SOURCES}/Engine/Base/Timer.cpp"
    "${SOURCES}/Engine/Base/Unzip.cpp"
    "${SOURCES}/Engine/Brushes/BrushArchive.cpp"
    "${SOURCES}/Engine/Brushes/BrushIO.cpp"
    "${SOURCES}/Engine/Graphics/DrawPort_RenderScene.cpp"
    "${SOURCES}/Engine/Graphics/Texture.cpp"
    "${SOURCES}/Engine/World/WorldIO.cpp"
  )
  add_dependencies(ps2-room-objects ps2-entities)
  target_include_directories(ps2-room-objects PRIVATE "${PS2_GENERATED_DIR}")
  target_link_libraries(ps2-room-objects PRIVATE Engine)
  target_compile_definitions(ps2-room-objects PRIVATE _MT=1 _REENTRANT=1 SE1_ZLIB=1)
endif()
