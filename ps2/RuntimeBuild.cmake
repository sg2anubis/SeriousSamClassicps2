set(runtime_sources ${ENGINE_SRCS} ${ENGINE_SAFEMATH_SRCS})
list(REMOVE_ITEM runtime_sources
  Engine/Base/CRC.cpp
  Engine/Base/Input.cpp
  Engine/Base/Lists.cpp
  Engine/Sound/SoundDecoder.cpp)
list(TRANSFORM runtime_sources PREPEND "${SOURCES}/")
set(runtime_generated ${ENGINE_GENERATED_SRCS})
list(TRANSFORM runtime_generated PREPEND "${SOURCES}/dreamcast/")

add_library(ps2-runtime-engine STATIC EXCLUDE_FROM_ALL
  ${runtime_sources} ${runtime_generated}
  "${SOURCES}/Engine/Base/Dreamcast/DCDynamicLoader.cpp"
  "${SOURCES}/Engine/Base/Dreamcast/DCGameAgent.cpp"
  runtime_platform.cpp music_stream.cpp encoded_audio.cpp spu_effects.cpp)
add_dependencies(ps2-runtime-engine ps2-entities)
target_include_directories(ps2-runtime-engine PRIVATE
  "${PS2_GENERATED_DIR}" "${SOURCES}/Engine/Base" "${SOURCES}/Engine/Ska"
  "${SOURCES}/Engine/zlib" "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ps2-runtime-engine PRIVATE Engine ps2-audio-platform)
target_compile_definitions(ps2-runtime-engine PRIVATE _MT=1 _REENTRANT=1 SE1_ZLIB=1 PS2_RUNTIME_UI=1)
target_compile_options(ps2-runtime-engine PRIVATE -ffunction-sections -fdata-sections)

set(PS2_VORBIS_PREFIX "$ENV{PS2SDK}/ports" CACHE PATH "Prefix of the PS2 Ogg and Vorbis libraries")
set(ps2_vorbis_include "${PS2_VORBIS_PREFIX}/include")
set(ps2_vorbis_lib "${PS2_VORBIS_PREFIX}/lib")
if(EXISTS "${ps2_vorbis_include}/vorbis/vorbisfile.h"
    AND EXISTS "${ps2_vorbis_lib}/libvorbisfile.a"
    AND EXISTS "${ps2_vorbis_lib}/libvorbis.a"
    AND EXISTS "${ps2_vorbis_lib}/libogg.a")
  set_property(SOURCE encoded_audio.cpp runtime_probe.cpp APPEND PROPERTY COMPILE_DEFINITIONS PS2_VORBIS=1)
  set_property(SOURCE encoded_audio.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${ps2_vorbis_include}")
  target_link_libraries(ps2-runtime-engine PRIVATE "${ps2_vorbis_lib}/libvorbisfile.a"
    "${ps2_vorbis_lib}/libvorbis.a" "${ps2_vorbis_lib}/libogg.a" -lm)
endif()

file(GLOB runtime_shaders CONFIGURE_DEPENDS "${SOURCES}/Shaders/*.cpp")
add_library(ps2-runtime-shaders STATIC EXCLUDE_FROM_ALL ${runtime_shaders})
add_dependencies(ps2-runtime-shaders ps2-entities)
target_include_directories(ps2-runtime-shaders PRIVATE "${PS2_GENERATED_DIR}")
target_link_libraries(ps2-runtime-shaders PRIVATE Engine)
target_compile_definitions(ps2-runtime-shaders PRIVATE _MT=1 _REENTRANT=1)
target_compile_options(ps2-runtime-shaders PRIVATE -ffunction-sections -fdata-sections)

set(static_symbols "${CMAKE_CURRENT_BINARY_DIR}/static_symbols.cpp")
set(static_generator "${SOURCES}/dreamcast/GenStaticSymbols.cmake")
add_custom_command(OUTPUT "${static_symbols}"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${SOURCES}/Shaders" "${PS2_GENERATED_DIR}/Shaders"
  COMMAND "${CMAKE_COMMAND}" "-DSRC=${PS2_GENERATED_DIR}" "-DOUT=${static_symbols}"
          "-DENTITIES=${ENTITY_STEMS}" -P "${static_generator}"
  DEPENDS ${entity_outputs} ${runtime_shaders} "${static_generator}"
  VERBATIM)

add_custom_target(ps2-static-symbols DEPENDS "${static_symbols}")
add_dependencies(ps2-static-symbols ps2-entities)

set(SSPS2_RAMP_PATH "xgkick" CACHE STRING "Courtyard ramp renderer: ee, readback, xgkick, or librw")
set_property(CACHE SSPS2_RAMP_PATH PROPERTY STRINGS ee readback xgkick librw)
if(NOT SSPS2_RAMP_PATH MATCHES "^(ee|readback|xgkick|librw)$")
  message(FATAL_ERROR "SSPS2_RAMP_PATH must be ee, readback, xgkick, or librw")
endif()
set(SSPS2_LIBRW_VU_DIR "" CACHE PATH "Directory containing the extracted librw VU program")
if(SSPS2_RAMP_PATH STREQUAL "librw" AND NOT EXISTS "${SSPS2_LIBRW_VU_DIR}/courtyard_librw_program.h")
  message(FATAL_ERROR "Set SSPS2_LIBRW_VU_DIR to the extracted librw VU program directory")
endif()
option(SSPS2_ROOM_STATIC_SHADOWS "Use coarse samples from authored brush shadows" OFF)
if(SSPS2_ROOM_STATIC_SHADOWS)
  target_compile_definitions(ps2-runtime-engine PRIVATE SSPS2_ROOM_STATIC_SHADOWS=1)
endif()
option(SSPS2_VU1_BUFFER_TEST "Run the two-output courtyard VU1 diagnostic" OFF)
option(SSPS2_MODEL_VU0 "Apply model placement with a VU0 macro-mode batch" OFF)
option(SSPS2_COURTYARD_DIRECT16 "Use direct-color courtyard textures for the hardware diagnostic" OFF)

option(SSPS2_USE_ROOM_TEXTURE_PACK "Load a ROOMTEX.PAK built from this level's textures" OFF)
option(SSPS2_CAPTURE_ROOM_TEXTURES "Capture decoded GS textures to PCSX2 host storage" OFF)

option(SSPS2_CAPTURE_LIBRW_RAMP "Export the opening ramp fixture to PCSX2 host storage" OFF)

option(SSPS2_CAPTURE_LIBRW_COURTYARD "Capture opening courtyard brush batches" OFF)
set(SSPS2_COURTYARD_FIXTURE "" CACHE PATH "Directory containing courtyard-data.inc")

find_program(SSPS2_BIN2C bin2c HINTS "$ENV{PS2SDK}/bin" REQUIRED)
set(usb_log_modules)
foreach(module IN ITEMS iomanX fileXio usbd bdm bdmfs_fatfs usbmass_bd)
  set(irx "$ENV{PS2SDK}/iop/irx/${module}.irx")
  set(generated "${PS2_GENERATED_DIR}/${module}_irx.c")
  add_custom_command(OUTPUT "${generated}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${PS2_GENERATED_DIR}"
    COMMAND "${SSPS2_BIN2C}" "${irx}" "${generated}" "${module}_irx"
    DEPENDS "${irx}" VERBATIM)
  list(APPEND usb_log_modules "${generated}")
endforeach()

set(SSPS2_BUILD_VERSION "001.91A")
add_custom_target(ps2-build-identity
  COMMAND "${CMAKE_COMMAND}" "-DVERSION=${SSPS2_BUILD_VERSION}"
    "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/ps2_build_id.h"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/BuildIdentity.cmake"
  BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/ps2_build_id.h"
  VERBATIM)
foreach(target IN ITEMS serioussam-runtime-probe serioussam-ps2)
  add_executable(${target} EXCLUDE_FROM_ALL
    runtime_probe.cpp runtime_render.cpp runtime_models.cpp runtime_hud.cpp
    runtime_brushes.cpp runtime_particles.cpp graphics_guard.cpp room_render.cpp usb_trace.cpp heap_trace.cpp
    ${usb_log_modules} "${static_symbols}")
  target_compile_definitions(${target} PRIVATE SSPS2_GPU_GUARD=1)
  add_dependencies(${target} ps2-static-symbols ps2-build-identity)
  target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
  target_link_options(${target} PRIVATE "LINKER:--wrap=_Znwj,--wrap=_Znaj,--wrap=malloc,--wrap=free,--wrap=calloc,--wrap=memalign,--wrap=realloc")
  set_target_properties(${target} PROPERTIES SUFFIX ".elf")
  target_include_directories(${target} PRIVATE "${PS2_GENERATED_DIR}")
  target_compile_definitions(${target} PRIVATE _MT=1 _REENTRANT=1 PS2_RUNTIME_UI=1)
  if(SSPS2_CAPTURE_LIBRW_COURTYARD)
    target_compile_definitions(${target} PRIVATE SSPS2_CAPTURE_LIBRW_COURTYARD=1)
  endif()
  if(SSPS2_ROOM_STATIC_SHADOWS)
    target_compile_definitions(${target} PRIVATE SSPS2_ROOM_STATIC_SHADOWS=1)
  endif()
  if(SSPS2_USE_ROOM_TEXTURE_PACK)
    target_compile_definitions(${target} PRIVATE SSPS2_USE_ROOM_TEXTURE_PACK=1)
  endif()
  if(SSPS2_CAPTURE_ROOM_TEXTURES)
    target_compile_definitions(${target} PRIVATE SSPS2_CAPTURE_ROOM_TEXTURES=1)
  endif()
  if(SSPS2_CAPTURE_LIBRW_RAMP)
    target_compile_definitions(${target} PRIVATE SSPS2_CAPTURE_LIBRW_RAMP=1)
  endif()
  if(SSPS2_RAMP_PATH STREQUAL "readback")
    target_compile_definitions(${target} PRIVATE SSPS2_RAMP_READBACK=1)
  elseif(SSPS2_RAMP_PATH STREQUAL "xgkick")
    target_compile_definitions(${target} PRIVATE SSPS2_RAMP_XGKICK=1)
  elseif(SSPS2_RAMP_PATH STREQUAL "librw")
    target_compile_definitions(${target} PRIVATE SSPS2_RAMP_LIBRW=1)
    target_include_directories(${target} PRIVATE "${SSPS2_LIBRW_VU_DIR}")
    if(SSPS2_VU1_BUFFER_TEST)
      target_compile_definitions(${target} PRIVATE SSPS2_VU1_BUFFER_TEST=1)
    endif()
  endif()
  if(SSPS2_MODEL_VU0)
    target_compile_definitions(${target} PRIVATE SSPS2_MODEL_VU0=1)
  endif()
  if(SSPS2_COURTYARD_DIRECT16)
    target_compile_definitions(${target} PRIVATE SSPS2_COURTYARD_DIRECT16=1)
  endif()
  target_link_libraries(${target} PRIVATE
    "-Wl,--start-group" ps2-runtime-engine ps2-game-code ps2-entity-code ps2-pad-platform
    ps2-runtime-shaders Engine ps2-engine-zlib ps2-audio-platform "-Wl,--end-group"
    -lps2ip -lgskit -ldmakit -ldebug -lpatches -lmc -lcdvd -lfileXio)
  target_link_options(${target} PRIVATE
    "LINKER:--gc-sections,--wrap=sceSifAddCmdHandler,-T,${CMAKE_CURRENT_SOURCE_DIR}/ee-exceptions.ld,-Map,${CMAKE_CURRENT_BINARY_DIR}/${target}.map")
  set_property(TARGET ${target} APPEND PROPERTY
    LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ee-exceptions.ld")
endforeach()
target_compile_definitions(serioussam-ps2 PRIVATE PS2_PLAY_DEFAULT=1)

if(SSPS2_COURTYARD_FIXTURE)
  add_executable(serioussam-courtyard-gs.elf experiments/librw/courtyard-gs.cpp room_render.cpp "${static_symbols}")
  add_dependencies(serioussam-courtyard-gs.elf ps2-static-symbols)
  target_include_directories(serioussam-courtyard-gs.elf PRIVATE "${SSPS2_COURTYARD_FIXTURE}" "${CMAKE_CURRENT_SOURCE_DIR}" "${PS2_GENERATED_DIR}")
  target_compile_definitions(serioussam-courtyard-gs.elf PRIVATE _MT=1 _REENTRANT=1 SSPS2_RAMP_XGKICK=1)
  target_link_libraries(serioussam-courtyard-gs.elf PRIVATE
    "-Wl,--start-group" ps2-runtime-engine ps2-runtime-shaders ps2-engine-zlib ps2-entity-code ps2-game-code ps2-pad-platform ps2-audio-platform Engine "-Wl,--end-group"
    -lgskit -ldmakit -ldebug -lpatches -lps2ip -lmc)
  target_link_options(serioussam-courtyard-gs.elf PRIVATE "LINKER:--gc-sections,--wrap=sceSifAddCmdHandler,-T,${CMAKE_CURRENT_SOURCE_DIR}/ee-exceptions.ld")
endif()
