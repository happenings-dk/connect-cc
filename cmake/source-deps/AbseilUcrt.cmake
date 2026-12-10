# AbseilUcrt.cmake | cmake/source-deps/AbseilUcrt.cmake | rev 0.1.0
include(CheckCXXSymbolExists)
check_cxx_symbol_exists(O_NONBLOCK "fcntl.h" CONNECTCPP_HAVE_O_NONBLOCK)
if(NOT CONNECTCPP_HAVE_O_NONBLOCK)
  function(connectcpp_apply_cctz_windows_fallback)
    # Match Abseil ddbdebc6c8fd305597fe03a0fc00411cf09801b0.
    # The source still checks fstat and S_ISREG before handing the file to stdio.
    set(time_dir "${CMAKE_CURRENT_SOURCE_DIR}/absl/time")
    set_property(SOURCE "${time_dir}/internal/cctz/src/time_zone_info.cc"
      DIRECTORY "${time_dir}" APPEND PROPERTY COMPILE_DEFINITIONS O_NONBLOCK=0)
  endfunction()
  cmake_language(DEFER CALL connectcpp_apply_cctz_windows_fallback)
endif()
