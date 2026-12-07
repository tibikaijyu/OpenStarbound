option(STAR_ENABLE_THINLTO "Build OpenStarbound with Clang ThinLTO" OFF)
set(STAR_PGO_MODE "OFF" CACHE STRING "Clang PGO mode: OFF, GENERATE, or USE")
set_property(CACHE STAR_PGO_MODE PROPERTY STRINGS OFF GENERATE USE)
set(STAR_PGO_PROFILE "" CACHE FILEPATH "Indexed LLVM profile for this build tree")

if(NOT STAR_PGO_MODE MATCHES "^(OFF|GENERATE|USE)$")
  message(FATAL_ERROR "STAR_PGO_MODE must be OFF, GENERATE, or USE.")
endif()

if(NOT STAR_ENABLE_THINLTO AND STAR_PGO_MODE STREQUAL "OFF")
  return()
endif()

if(NOT CMAKE_C_COMPILER_ID MATCHES "^(Apple)?Clang$"
    OR NOT CMAKE_CXX_COMPILER_ID MATCHES "^(Apple)?Clang$")
  message(FATAL_ERROR "OpenStarbound ThinLTO and PGO require a Clang C and C++ toolchain.")
endif()

if(STAR_ENABLE_THINLTO)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT star_ipo_supported OUTPUT star_ipo_error LANGUAGES C CXX)
  if(NOT star_ipo_supported)
    message(FATAL_ERROR "The selected Clang toolchain cannot link with LTO:\n${star_ipo_error}")
  endif()
  if(NOT "-flto=thin" IN_LIST CMAKE_C_COMPILE_OPTIONS_IPO
      OR NOT "-flto=thin" IN_LIST CMAKE_CXX_COMPILE_OPTIONS_IPO)
    message(FATAL_ERROR "The selected Clang toolchain does not provide ThinLTO.")
  endif()
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

if(STAR_PGO_MODE STREQUAL "GENERATE")
  include(CheckLinkerFlag)
  check_linker_flag(CXX "-fprofile-generate" STAR_PGO_RUNTIME_AVAILABLE)
  if(NOT STAR_PGO_RUNTIME_AVAILABLE)
    message(FATAL_ERROR "Clang's profile generation runtime could not be linked.")
  endif()
  add_compile_options(
    "$<$<COMPILE_LANGUAGE:C,CXX>:-fprofile-generate>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-fprofile-update=atomic>"
  )
  add_link_options(-fprofile-generate)
elseif(STAR_PGO_MODE STREQUAL "USE")
  if(NOT EXISTS "${STAR_PGO_PROFILE}" OR IS_DIRECTORY "${STAR_PGO_PROFILE}")
    message(FATAL_ERROR "Set STAR_PGO_PROFILE to the indexed profile produced by llvm-profdata merge.")
  endif()

  # Reconfigure when the original profile is replaced. Including the checksum
  # in the compiler argument also rebuilds objects when its contents change.
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${STAR_PGO_PROFILE}")
  file(SHA256 "${STAR_PGO_PROFILE}" star_pgo_checksum)
  set(star_profile "${CMAKE_CURRENT_BINARY_DIR}/pgo/${star_pgo_checksum}.profdata")
  configure_file("${STAR_PGO_PROFILE}" "${star_profile}" COPYONLY)
  add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-fprofile-use=${star_profile}>")
endif()
