# ucrt64-cross.cmake | cmake/toolchains/ucrt64-cross.cmake | rev 0.1.0
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

set(CONNECTCPP_UCRT64_BIN_DIR "" CACHE PATH "Directory containing the Linux-hosted UCRT64 toolchain")
set(ucrt64_triplet x86_64-w64-mingw32ucrt)
find_program(CMAKE_C_COMPILER NAMES ${ucrt64_triplet}-gcc
  HINTS "${CONNECTCPP_UCRT64_BIN_DIR}" REQUIRED)
find_program(CMAKE_CXX_COMPILER NAMES ${ucrt64_triplet}-g++
  HINTS "${CONNECTCPP_UCRT64_BIN_DIR}" REQUIRED)
find_program(CMAKE_RC_COMPILER NAMES ${ucrt64_triplet}-windres
  HINTS "${CONNECTCPP_UCRT64_BIN_DIR}" REQUIRED)

get_filename_component(ucrt64_bin_dir "${CMAKE_C_COMPILER}" DIRECTORY)
get_filename_component(ucrt64_sysroot "${ucrt64_bin_dir}/../${ucrt64_triplet}" ABSOLUTE)
list(APPEND CMAKE_FIND_ROOT_PATH "${ucrt64_sysroot}"
  ${CONNECTCPP_SOURCE_DEPS_PREFIX} ${CMAKE_PREFIX_PATH})
if(CMAKE_INSTALL_PREFIX AND NOT CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
  list(APPEND CMAKE_FIND_ROOT_PATH "${CMAKE_INSTALL_PREFIX}")
endif()
list(REMOVE_DUPLICATES CMAKE_FIND_ROOT_PATH)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES CONNECTCPP_UCRT64_BIN_DIR
  CONNECTCPP_SOURCE_DEPS_PREFIX)

# Tools such as protoc run on Linux. Headers, libraries, and packages target Windows.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# Link the GNU compiler runtimes into the Windows executables.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")
