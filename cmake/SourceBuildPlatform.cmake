# SourceBuildPlatform.cmake | cmake/SourceBuildPlatform.cmake | rev 0.1.0
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
  return()
endif()
if(NOT MINGW)
  message(FATAL_ERROR "The source dependency build supports native Linux and UCRT64 Windows")
endif()
include(CheckCXXSourceCompiles)
block()
  set(CMAKE_TRY_COMPILE_TARGET_TYPE EXECUTABLE)
  check_cxx_source_compiles([=[
#include <_mingw.h>
#include <chrono>
#include <thread>
#if !defined(_UCRT) || !defined(__x86_64__)
#error This toolchain does not target x86-64 UCRT.
#endif
int main() {
  const auto steady_begin = std::chrono::steady_clock::now();
  const auto system_begin = std::chrono::system_clock::now();
  std::thread worker([] {});
  worker.join();
  return std::chrono::steady_clock::now() < steady_begin ||
         std::chrono::system_clock::now() < system_begin;
}
]=] CONNECTCPP_UCRT64_RUNTIME_WORKS)
endblock()
if(NOT CONNECTCPP_UCRT64_RUNTIME_WORKS)
  message(FATAL_ERROR
    "The Windows source dependency build requires matching x86-64 UCRT compiler and runtime packages. A C++ thread and clock link check failed.")
endif()
