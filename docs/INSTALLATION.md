# Install the SDK and start another project

Connect C++ provides a compiled C++20 library, a Protobuf service generator,
and the `connectcpp` developer CLI. Install the SDK once into a user-owned
prefix, then generate and build independent projects without copying this repo.
The CLI remembers the dependency/toolchain paths used to build the SDK.

This is an independent, pre-release project. Distribution currently uses a
source checkout.
There is no public registry package or stable binary ABI promise. Pin a source
revision and dependency baseline in reproducible builds.

## Prerequisites

Install Go 1.26+, CMake 3.25+, Ninja, and a C++20 compiler. Dependencies are
Protobuf, Asio, Abseil, OpenSSL, nghttp2, llhttp, zlib, and pkg-config.
Go is needed for the CLI/generator build, not by the compiled application.
Use the same Protobuf compiler and runtime versions.

On macOS with Homebrew:

```sh
brew install go cmake ninja pkgconf protobuf asio abseil openssl@3 libnghttp2 llhttp
```

The setup command discovers Homebrew's prefix. The pinned vcpkg checkout below
supports the Linux, macOS and Windows MSVC workflow. Linux x86-64 and MSYS2/UCRT64
can also use the pinned source build. For Windows MSVC, use a compiler-enabled
developer terminal.

## Build from pinned sources

This workflow builds the SDK, GoogleTest and the gRPC comparison benchmark from
the archives listed in [DEPENDENCIES.md](DEPENDENCIES.md#pinned-source-build-for-linux-and-ucrt64).
Install Bash, GNU coreutils, GNU tar, sed, gzip, curl, Git, CMake 3.25 or newer,
Ninja, GNU Make, Perl, a C++20 toolchain and Go 1.26 or newer.

On Linux, unpack `xpack-gcc-15.2.0-1-linux-x64.tar.gz` under a directory of your
choice. Run from the Connect C++ checkout and pass the absolute paths to the
compiler binaries. [xPack GCC 15.2.0-1](https://github.com/xpack-dev-tools/gcc-xpack/releases/tag/v15.2.0-1)

```sh
xpack="/absolute/path/to/xpack-gcc-15.2.0-1"
bash scripts/build-alternate.sh --build-dir "$PWD/build-source" --jobs 3 \
  --cc "$xpack/bin/gcc" --cxx "$xpack/bin/g++"
```

On Windows, start the **MSYS2 UCRT64** terminal and install the native Windows
compiler and build tools. This workflow builds x86-64 binaries against the
Universal C Runtime. [MSYS2 environments](https://www.msys2.org/docs/environments/) ·
[CMake in MSYS2](https://www.msys2.org/docs/cmake/)

```sh
pacman -S --needed git curl make perl \
  mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake \
  mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-go
bash scripts/build-alternate.sh --build-dir "$PWD/build-ucrt64" --jobs 3
```

Use an independent build directory for each toolchain. The wrapper verifies
and extracts the archives into `vendor/`, builds the dependencies, and builds
the SDK. It installs the dependencies to `deps` and the SDK to `install` under
the selected build directory. The script removes staged archives after
extraction. The extracted sources stay available for incremental rebuilds.

Use both prefixes when configuring a CMake consumer of this SDK.
[Install packages built from pinned sources](PACKAGING.md#install-packages-built-from-pinned-sources)

This workflow uses a direct CMake install. The `connectcpp setup` workflow
below writes SDK metadata for the CLI in its own install prefix.

Use the matching `protoc` from the dependency prefix for C++ message
generation. [Edition 2026 C++ messages](CODEGEN.md#protobuf-edition-2026-messages)

The fetch script also accepts pinned archives already in `vendor/`. It removes
verified archives from that directory after publishing or reusing their
sources. Use a separate cache to retain the archives.

In UCRT64, the fetch script extracts files and directories before processing
the archived symlinks. MSYS2 can then copy each link target into place.
[MSYS2 symlink handling](https://www.msys2.org/docs/symlinks/)

Add `--archive-dir /path/to/archives` to use a local archive cache. The cache
needs all 12 archives listed by the fetch script, including RE2, c-ares and
grpc-proto. For the attached zlib archive, either `zlib-1.4.tar.gz` or
`zlib-1.4.tar(1).gz` works. The option covers the dependency archives. The
conformance checkout and Go modules use their own caches. Use
`--conformance-source /path/to/conformance` to supply the pinned conformance
checkout locally.

For direct Go commands in a checkout with extracted dependency sources, use
`-mod=readonly`. For example, `go test -mod=readonly ./...` resolves modules
through `go.mod`. CMake selects this mode for the source build and for other
builds with a `vendor/` directory that lacks `vendor/modules.txt`.

The wrapper runs CTest before installing a native SDK. Run
`ctest --test-dir build-source/project --output-on-failure` to repeat those
tests. For the native UCRT64 example, use `build-ucrt64/project`.

### Cross-compile for UCRT64 from Linux

Build the Linux dependency prefix first. Its `protoc`, `grpc_cpp_plugin` and
`protoc-gen-connectcpp-grpc` run on Linux during the Windows build. The last
tool generates the benchmark's Edition 2026 gRPC bindings. Select a
Linux-hosted MinGW-w64 compiler that targets the Universal C Runtime. The
included CMake toolchain looks for `x86_64-w64-mingw32ucrt-*` executables on
`PATH`.

```sh
cross_bin="/absolute/path/to/ucrt64-cross/bin"
host_prefix="$PWD/build-source/deps"
PATH="$cross_bin:$host_prefix/bin:$PATH" bash scripts/build-alternate.sh \
  --build-dir "$PWD/build-ucrt64-cross" --jobs 3 \
  --toolchain "$PWD/cmake/toolchains/ucrt64-cross.cmake" \
  --host-prefix "$host_prefix"
```

The cross build checks compilation and linking of Windows targets. To run
CTest on Windows, use the native UCRT64 workflow above.

## Install once

From a Connect C++ checkout with dependencies available:

```sh
./install.sh
# Equivalent on every platform:
go run -mod=readonly ./cmd/connectcpp setup --source .
```

PowerShell also supports `./install.ps1`. The default prefix is `~/.local`;
select another with `--prefix /path/to/sdk`. Add its `bin` directory to `PATH`.
On POSIX shells, for the current terminal:

```sh
export PATH="$HOME/.local/bin:$PATH"
connectcpp doctor
```

PowerShell, for the current terminal:

```powershell
$env:Path = "$HOME\.local\bin;$env:Path"
connectcpp doctor
```

Setup builds the runtime and tools, installs the CMake package and headers, and
publishes `PREFIX/share/connectcpp/sdk.json` after checking the installed files.
The local file contains `format`, `cmake_args`, and `configuration`. Setup
records the effective `CMAKE_INSTALL_*` definitions in `cmake_args` for both
standard and custom layouts. The CLI uses those definitions to locate its
installed tools, libraries and headers. The `format` field describes the
local metadata representation. When directory definitions are absent, the
CLI uses the standard `bin`, `lib`, and `include` destinations.
To update in place, finish builds using the prefix and run the bootstrap
command from the desired checkout. On Windows, close the installed SDK
tools before running `install.ps1` so the installer can replace them.
Rebuild the SDK and each consumer together with the installed headers and
generated bindings. The CLI refreshes the CMake configuration when setup or
build arguments change, including when a consumer selects another SDK prefix.
Repeating a build with the same arguments preserves the CMake cache. If a
compiler or a dependency is replaced in place at the same path, use an empty
build directory.

For upgrades with rollback, build each SDK in its own prefix and build
directory. Run `connectcpp doctor --prefix PATH` and build a consumer before
switching the application to the new prefix. Keep the previous prefix
available until the upgrade is accepted. An in-place CMake install writes
files individually. Use distinct prefixes when consumers need uninterrupted
access to the previous SDK during installation.

For a pinned vcpkg installation, first clone and bootstrap the version in
[DEPENDENCIES.md](DEPENDENCIES.md), then pass its toolchain file to setup:

```sh
go run -mod=readonly ./cmd/connectcpp setup --source . \
  --cmake-arg "-DCMAKE_TOOLCHAIN_FILE=$PWD/build/vcpkg/scripts/buildsystems/vcpkg.cmake"
```

On Windows use the equivalent absolute Windows path and `bootstrap-vcpkg.bat`.
`--cmake-arg` is repeatable. Use it to set `VCPKG_TARGET_TRIPLET`,
`VCPKG_HOST_TRIPLET`, `VCPKG_INSTALLED_DIR`, `CMAKE_CXX_COMPILER`, or an explicit
`CMAKE_PREFIX_PATH`. Set the installation prefix and build configuration with
`--prefix` and `--config`. The toolchain and dependency locations must remain
available for future application builds. Use separate `--build-dir` values to
keep multiple ABI, compiler, architecture, or runtime builds, and install
incompatible configurations into distinct prefixes. The convenience CLI builds
a native SDK. For cross-compilation, supply host generators with your CMake
toolchain flow.

Set `CMAKE_INSTALL_BINDIR`, `CMAKE_INSTALL_LIBDIR`, or
`CMAKE_INSTALL_INCLUDEDIR` with `--cmake-arg` to use a custom layout.
Relative directories are under the SDK prefix. CMake uses absolute directories
as supplied, so choose distinct absolute destinations when keeping multiple
SDKs. Add the configured binary directory to `PATH`. Use `--prefix` for
`build` and `doctor` when the binary directory is outside the prefix.
Consumer builds use their own CMake install destinations.

## Create a project

```sh
connectcpp new hello
cd hello
connectcpp build
./build/greeter serve
```

In another terminal:

```sh
./build/greeter call http://127.0.0.1:8080 Ada
```

The result is `Hello, Ada`. Windows uses `build\greeter.exe`.
The build also runs a real TCP client/server round-trip test. The starter listens
on loopback over cleartext HTTP/1.1; Ctrl+C stops admission and drains connections.
Use verified TLS for remote services and HTTP/2 for bidirectional streaming.

Edit `proto/greet/v1/greet.proto` and the handler in `src/main.cc`, then rerun
`connectcpp build`. CMake regenerates messages and service bindings. The project
is ordinary CMake and can use another build frontend at any time.

`connectcpp build --prefix /path/to/sdk /path/to/project` selects another SDK.
`CONNECTCPP_ROOT` also selects a prefix; otherwise the CLI discovers metadata
relative to its own installed executable and finally tries `~/.local`.
`setup --config Debug --prefix PATH --build-dir PATH` creates a separate Debug
SDK. `build` defaults to the SDK's configuration; `build --config Debug` overrides
it, but the SDK and dependencies must provide compatible Debug libraries on
platforms that require them. `doctor` checks tools
and installed files; the build is the actual dependency/compile check.

On Unix, interrupting or terminating the CLI cancels the active build command
and processes in its group. A tool that starts a separate group or session can
outlive that cancellation. If a descendant holds a captured output pipe open
after the command exits, the bounded wait ends and the CLI terminates its
remaining group. On Windows, the CLI cancels the immediate command and bounds
the wait for captured output pipes.

## Existing CMake project

```cmake
find_package(connectcpp CONFIG REQUIRED)
connectcpp_generate(TARGET my_api
  PROTO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/proto"
  SERVICES greet/v1/greet.proto
  MESSAGES shared/v1/types.proto)
add_executable(my_app main.cc)
target_link_libraries(my_app PRIVATE my_api)
```

Omit `MESSAGES` when no message-only schema needs generating. `SERVICES` schemas
produce `.pb.*` and `.connect.*`; `MESSAGES` schemas produce `.pb.*` only. Import
paths are relative to `PROTO_ROOT`. `IMPORT_DIRS` adds search roots; it does not
link imported message implementations automatically. List those messages or link
the library that owns them. Generated files live in the build tree and imported
schema changes trigger regeneration. The helper selects Lite message generation
when the installed SDK uses Lite; see [PROTOBUF_LITE.md](PROTOBUF_LITE.md).
Use the grouped generation workflow for a collision check across multiple
service schemas. [Code generation](CODEGEN.md)

For manual CMake use, set `CMAKE_PREFIX_PATH` to the SDK prefix and dependency
prefixes (or use the matching vcpkg/Conan toolchain). The generator is found in
the SDK's tool directory before other search paths. Set `CONNECTCPP_PROTOC_GEN`
to use a separate host generator. An SDK installed without the tools searches
the normal CMake program paths. To discard a cached generator path from an
older SDK, pass `-UCONNECTCPP_PROTOC_GEN` when reconfiguring the consumer.
The CLI's `sdk.json` records the equivalent dependency arguments for inspection.

The Go module path is `github.com/happenings-dk/connect-cc`. In environments with
repository access, the tools can also be installed with `go install` at a pinned
revision. This installs the tools only; `setup` still needs a source checkout and
C++ dependencies to build the SDK. Do not mistake `go install` for installing the
C++ runtime or a published binary package.

## Agent skill

```sh
connectcpp skill install
```

This installs `connect-cpp` into `~/.agents/skills/connect-cpp`. Agents that do not
discover that shared directory can use `--dir ~/.codex/skills/connect-cpp`, a
Claude skill directory, or a link to the shared copy. Installation refuses to
overwrite an existing skill. Review/merge local skill changes before upgrading.
Combine it with the general `connectrpc` and `google-cpp-style` skills.
