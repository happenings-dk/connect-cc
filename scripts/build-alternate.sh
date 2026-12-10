#!/usr/bin/env bash
# build-alternate.sh | scripts/build-alternate.sh | rev 0.1.0
set -euo pipefail

die() { printf '%s\n' "$*" >&2; exit 1; }

source_dir=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
build_dir="$source_dir/build/alternate"
archive_dir=
conformance_source=
cc=
cxx=
toolchain=
host_prefix=
jobs=3
while (($#)); do
  case $1 in
    -h|--help)
      cat <<'USAGE'
Usage: scripts/build-alternate.sh [--archive-dir DIR] [--build-dir DIR]
                                  [--jobs N] [--cc FILE --cxx FILE]
                                  [--conformance-source DIR]
                                  [--toolchain FILE --host-prefix DIR]
Build the pinned dependencies, SDK, tests, and benchmarks on Linux or
MSYS2 UCRT64. Use a completed Linux dependency prefix for cross-compilation.
USAGE
      exit 0 ;;
    --archive-dir|--build-dir|--jobs|--cc|--cxx|--toolchain|--host-prefix|--conformance-source)
      (($# >= 2)) || die "Missing value for $1"
      [[ -n $2 && $2 != --* ]] || die "Missing value for $1"
      case $1 in
        --archive-dir) archive_dir=$2 ;;
        --build-dir) build_dir=$2 ;;
        --jobs) jobs=$2 ;;
        --cc) cc=$2 ;;
        --cxx) cxx=$2 ;;
        --toolchain) toolchain=$2 ;;
        --host-prefix) host_prefix=$2 ;;
        --conformance-source) conformance_source=$2 ;;
      esac
      shift 2 ;;
    *) die "Unknown argument: $1" ;;
  esac
done
[[ $jobs =~ ^[1-9][0-9]*$ ]] || die "--jobs must be a positive integer"

case $(uname -s) in
  Linux) platform=linux ;;
  MINGW*|MSYS*)
    [[ ${MSYSTEM:-} == UCRT64 ]] || die "Run from the MSYS2 UCRT64 shell"
    platform=ucrt64 ;;
  *) die "This script supports Linux and MSYS2 UCRT64" ;;
esac
if [[ -n $toolchain ]]; then
  [[ $platform == linux && -n $host_prefix && -f $toolchain ]] ||
    die "Cross-compilation requires Linux, a toolchain file, and --host-prefix"
  [[ -x $host_prefix/bin/protoc && -x $host_prefix/bin/grpc_cpp_plugin &&
     -x $host_prefix/bin/protoc-gen-connectcpp-grpc ]] ||
    die "The native prefix must contain protoc, grpc_cpp_plugin, and protoc-gen-connectcpp-grpc"
  host_protoc_version=$("$host_prefix/bin/protoc" --version) ||
    die "Cannot run the host protoc"
  [[ $host_protoc_version == "libprotoc 37.0" || $host_protoc_version == "libprotoc 37.0.0" ]] ||
    die "The host protoc must be version 37.0"
  "$host_prefix/bin/grpc_cpp_plugin" </dev/null >/dev/null ||
    die "Cannot run the host grpc_cpp_plugin"
  "$host_prefix/bin/protoc-gen-connectcpp-grpc" </dev/null >/dev/null ||
    die "Cannot run the host protoc-gen-connectcpp-grpc"
elif [[ -n $host_prefix ]]; then
  die "--host-prefix requires --toolchain"
fi
for tool in cmake ninja ctest make perl go; do
  command -v "$tool" >/dev/null || die "Required tool not found: $tool"
done
go version >/dev/null || die "Cannot run the Go toolchain"
[[ -z $conformance_source || -d $conformance_source ]] ||
  die "Conformance source directory not found: $conformance_source"

# Give Windows CMake native paths in cache values as well as -S and -B.
cmake_path() {
  if [[ $platform == ucrt64 ]]; then
    cygpath -am "$1"
  elif [[ $1 == /* ]]; then
    printf '%s\n' "$1"
  else
    printf '%s/%s\n' "$PWD" "$1"
  fi
}

mkdir -p -- "$build_dir"
build_dir=$(CDPATH='' cd -- "$build_dir" && pwd -P)
prefix=$(cmake_path "$build_dir/deps")
dependency_build=$(cmake_path "$build_dir/dependency-build")
project_build=$(cmake_path "$build_dir/project")
install_dir=$(cmake_path "$build_dir/install")
vendor="$source_dir/vendor"
fetch_args=(--vendor-dir "$vendor")
if [[ -n $archive_dir ]]; then fetch_args+=(--archive-dir "$archive_dir"); fi
common=(-G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_FLAGS_RELEASE=-O1 -DNDEBUG")
dependency_args=("-DCMAKE_C_FLAGS_RELEASE=-O1 -DNDEBUG")
if [[ -n $cc ]]; then
  compiler=$(command -v -- "$cc") || die "C compiler not found: $cc"
  dependency_args+=("-DCMAKE_C_COMPILER=$(cmake_path "$compiler")")
fi
if [[ -n $cxx ]]; then
  compiler=$(command -v -- "$cxx") || die "C++ compiler not found: $cxx"
  common+=("-DCMAKE_CXX_COMPILER=$(cmake_path "$compiler")")
fi
host_protoc_args=()
host_stock_grpc_args=()
host_edition_grpc_args=()
if [[ -n $toolchain ]]; then
  common+=("-DCMAKE_TOOLCHAIN_FILE=$(cmake_path "$toolchain")")
  host_protoc_args+=("-DCONNECTCPP_HOST_PROTOC=$(cmake_path "$host_prefix/bin/protoc")")
  host_stock_grpc_args+=("-DCONNECTCPP_HOST_GRPC_CPP_PLUGIN=$(cmake_path "$host_prefix/bin/grpc_cpp_plugin")")
  host_edition_grpc_args+=("-DCONNECTCPP_HOST_GRPC_EDITION_PLUGIN=$(cmake_path "$host_prefix/bin/protoc-gen-connectcpp-grpc")")
fi
conformance_args=()
if [[ -n $conformance_source ]]; then
  conformance_args+=("-DFETCHCONTENT_SOURCE_DIR_CONNECTCPP_CONFORMANCE_SOURCE=$(cmake_path "$conformance_source")")
fi

"$source_dir/scripts/fetch-dependencies.sh" "${fetch_args[@]}"
cmake -S "$(cmake_path "$source_dir/cmake/source-deps")" -B "$dependency_build" \
  "${common[@]}" "${dependency_args[@]}" "${host_protoc_args[@]}" "${host_stock_grpc_args[@]}" \
  "-DCMAKE_INSTALL_PREFIX=$prefix" \
  "-DCONNECTCPP_VENDOR_DIR=$(cmake_path "$vendor")" "-DCONNECTCPP_SOURCE_DEPS_JOBS=$jobs"
cmake --build "$dependency_build" --parallel 1
cmake -S "$(cmake_path "$source_dir")" -B "$project_build" \
  "${common[@]}" "${host_protoc_args[@]}" "${host_edition_grpc_args[@]}" "${conformance_args[@]}" \
  "-DCMAKE_INSTALL_PREFIX=$install_dir" "-DCONNECTCPP_SOURCE_DEPS_PREFIX=$prefix" \
  -DBUILD_TESTING=ON -DCONNECTCPP_BUILD_GENERATOR=ON -DCONNECTCPP_BUILD_CONFORMANCE=ON \
  -DCONNECTCPP_BUILD_BENCHMARKS=ON -DCONNECTCPP_BUILD_LOOPBACK_BENCHMARK=ON
cmake --build "$project_build" --parallel "$jobs"
if [[ -z $toolchain ]]; then
  ctest --test-dir "$project_build" --parallel "$jobs" --output-on-failure
fi
cmake --install "$project_build"
