# Reproducible dependencies

## Pinned source build for Linux and UCRT64

The alternate source build uses the same archive versions for Linux x86-64
and Windows x86-64 with MinGW-w64 UCRT. The fetch script verifies each
archive's SHA-256 digest before extracting it. See the
[installation guide](INSTALLATION.md#build-from-pinned-sources) for build and
test commands.

| Dependency | Linux x86-64 source version | Windows x86-64 UCRT source version |
| --- | --- | --- |
| Abseil LTS | 20260817.0 | 20260817.0 |
| Asio | 1.38.2 | 1.38.2 |
| GoogleTest | 1.18.0 | 1.18.0 |
| gRPC C++ | 1.86.0 | 1.86.0 |
| llhttp | 9.5.0 | 9.5.0 |
| nghttp2 | 1.71.0 | 1.71.0 |
| OpenSSL LTS | 3.5.10 | 3.5.10 |
| Protocol Buffers and matching `protoc` | 37.0 (C++ `7.37.0`) | 37.0 (C++ `7.37.0`) |
| zlib | 1.4 | 1.4 |

The gRPC 1.86.0 release archive omits three submodules used by the C++ build.
The fetch script pins their archives and digests for both targets. The
`grpc-proto` archive supplies schemas for reflection, channelz and health.

| Source | gRPC 1.86.0 submodule commit |
| --- | --- |
| RE2 | `0c5616df9c0aaa44c9440d87422012423d91c7d1` |
| c-ares | `bc91829cce983a35ec01f5dbc05465858a3df469` |
| grpc-proto | `dd549fc4ed04b60b0fdd3866b82ef0a7c87c6e4f` |

GoogleTest supports the project tests. The dependency build selects the gRPC
C++ generator and runtime targets. It installs upstream `grpc_cpp_plugin` for
gRPC's generated sources and builds `protoc-gen-connectcpp-grpc` with the same
gRPC C++ emitter for the Edition 2026 comparison harness. Installed Connect C++
applications use the project's own gRPC protocol implementation.
[Comparison benchmark](../benchmarks/README.md)

The Linux Full SDK passed generated unary calls with Protobuf 37.0 Edition
2026 C++ messages, including custom namespaces in the same file and in an
imported file. The Connect generator uses `google.golang.org/protobuf`
v1.37.0-rc.1 to resolve Edition 2026 descriptors.
[Edition 2026 C++ messages](CODEGEN.md#protobuf-edition-2026-messages)

### Source build qualification

| Target | Tested toolchain | Verified results |
| --- | --- | --- |
| Linux x86-64 | xPack GCC 15.2.0-1 | Full SDK: 292 CTest passes, including 8,698 official conformance cases across ten CTest entries. Lite SDK: 43 CTest passes. Installed consumers built and ran. |
| Windows x86-64 UCRT, cross-compiled on Linux | Debian GCC package `15.2.0-12+28.3`, MinGW-w64 UCRT `13.0.0-2`, GNU binutils 2.44 | Pinned packages and SDK built and installed. The tests, conformance runner, interoperability tools and both benchmarks linked as Windows x86-64 executables. Import checks confirmed UCRT for the C++ executables. An installed Edition 2026 CMake consumer linked successfully. |

The Linux Edition 2026 comparison completed 480 measured RPCs across 30
scenarios. A follow-up cross-schema check used the Edition 2026 and proto3
clients and servers in both directions and completed 960 measured RPCs across
60 scenarios. Both checks reported zero errors.

The cross build's Go generator test passed on the Linux build host. Native
Windows runtime test results are unverified.

## Package-manager baselines

The vcpkg baseline below and the separately locked Conan graph are both tested.
See PACKAGING.md for package-manager commands and the differences in their
nghttp2/llhttp versions.

The development manifest `vcpkg.json` selects the registry revision
`3d22b64585ca026e881728fd87e541c23a611a43`. Use that same vcpkg checkout in CI and
local builds; do not silently update the registry or bootstrap tool. Every port
in this checkout records its source revision and archive checksum.

| Dependency | Selected version |
| --- | --- |
| Abseil | 20260107.1, port revision 3 |
| Asio | 1.38.2 |
| GoogleTest | 1.18.0 |
| llhttp | 9.4.3 |
| nghttp2 | 1.71.0 |
| OpenSSL | 3.6.5, port revision 2 |
| Protobuf | 7.36.2, port revision 1 |
| zlib | 1.4 |
| pkgconf (build host) | 3.0.3, port revision 1 |

The optional `benchmarks` manifest feature adds native gRPC C++ 1.84.0 and its
registry-pinned dependencies. It uses a separate installed directory in
`ci/run-benchmarks.sh`; runtime consumers do not acquire this dependency.

The pinned dependency stack has passed hosted Linux x86-64 GCC/Clang, Linux
arm64 and macOS builds, including all conformance profiles and installed
consumers. Separate Homebrew builds on arm64 macOS use Protobuf 36.1 and
OpenSSL 4.1. Windows MSVC also passes the full suite and installed consumers.
See [HOSTED_VERIFICATION.md](HOSTED_VERIFICATION.md) for
exact revisions and results, rather than inferring support from a manifest.

The Linux baseline requires GCC 14 or Clang 18. GCC 13.3 hits an internal compiler
error while compiling coroutine-heavy integration tests; GCC 14.2 compiles the
same tests. No tests are disabled to accommodate that compiler failure.
`ci/Dockerfile`, `ci/triplets/x64-linux.cmake`, and `ci/run-linux.sh` record the
container, release-only dependency triplet and local reproduction commands.

The manifest follows Microsoft's [baseline versioning](https://learn.microsoft.com/en-us/vcpkg/users/versioning)
model. The checked-out registry also fixes transitive port definitions and
build helpers. Upgrade it deliberately, rebuild generated protobuf code, and
rerun the full official matrix. The protobuf compiler and C++ runtime must match;
there is no stable binary ABI promise for this library.

Example setup (a vcpkg checkout can live outside the source tree):

```sh
git clone https://github.com/microsoft/vcpkg.git build/vcpkg
git -C build/vcpkg checkout 3d22b64585ca026e881728fd87e541c23a611a43
./build/vcpkg/bootstrap-vcpkg.sh -disableMetrics
cmake -S . -B build-vcpkg -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/build/vcpkg/scripts/buildsystems/vcpkg.cmake" \
  -DCMAKE_BUILD_TYPE=Release \
  -DCONNECTCPP_BUILD_CONFORMANCE=ON
cmake --build build-vcpkg
ctest --test-dir build-vcpkg --output-on-failure
```

Windows uses `bootstrap-vcpkg.bat`. Run from a compiler-enabled developer shell.
The default manifest feature includes GoogleTest. Runtime-only consumers can set
`VCPKG_MANIFEST_NO_DEFAULT_FEATURES=ON`, `BUILD_TESTING=OFF`, and
`CONNECTCPP_BUILD_GENERATOR=OFF` together. Compiler/tool versions and target
triplets must also be recorded for reproducible binaries; a dependency baseline
alone does not make builds bit-for-bit identical.

Go dependencies are locked by `go.mod` and `go.sum`. The Go version requirement
is in `go.mod`. The official conformance source is pinned to a Git commit in
`cmake/Conformance.cmake`. `cmake/GoogleTest.cmake` records a separate archive
digest for GoogleTest sanitizer builds.
