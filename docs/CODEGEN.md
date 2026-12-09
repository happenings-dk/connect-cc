# C++ service generation

The Go plugin generates `.connect.h` and `.connect.cc` files next to Google's
`.pb.h`/`.pb.cc` messages. It reads ordinary protoc plugin requests and does not
require `go_package` or any Go-specific schema options.

## Generate related schemas together

The plugin checks for generated C++ binding collisions across the service
schemas requested in one invocation. Pass all related service files as inputs
for a combined check. Imports provide type information, so list the service
files explicitly.

The supplied `buf.gen.yaml` sets `strategy: all` for the local Connect plugin.
Keep the related schemas in the same input to `buf generate` so Buf passes
them to the plugin together. The repository fixtures include Edition 2024,
which requires a Buf release that supports that edition.
[Buf plugin invocation strategies](https://buf.build/docs/configuration/v2/buf-gen-yaml/#strategy)

```sh
go build -o bin/protoc-gen-connect-cpp ./cmd/protoc-gen-connect-cpp
buf generate tests/proto --template buf.gen.yaml
```

With direct `protoc` generation, list the service files together in one command:

```sh
mkdir -p build/generated
protoc -I tests/proto \
  --cpp_out=build/generated \
  --plugin=protoc-gen-connect-cpp="$PWD/bin/protoc-gen-connect-cpp" \
  --connect-cpp_out=build/generated \
  test/v1/echo.proto interop/v1/service.proto shared/v1/types.proto
```

CMake builds the plugin and compiles generated fixtures when testing is enabled.
Set `CONNECTCPP_BUILD_GENERATOR=OFF` to build only the C++ runtime without Go.
The plugin is installed in `bin` when built. The installed
`connectcpp_generate` CMake helper invokes `protoc` once per schema to track
its import dependencies. Use grouped `protoc` or Buf generation when the check
must cover multiple service files.

## Generated API

For service `test.v1.Echo`, the generated API lives in
`connectrpc::generated::test::v1` and contains:

- `EchoClient`, which owns a runtime `connectrpc::Client`. Pass an existing
  client to copy it or pass a temporary to move it into the stub.
- `EchoHandler`, an abstract coroutine interface to implement.
- `RegisterEchoHandler(server, handler)`, which checks every method for conflicts
  before registering any method. Register services before starting the server.

An operation returned by the stub retains its transport hooks and interceptors.
Keep any objects borrowed by those hooks alive while calls are in progress.
Registered servers and handlers must outlive their calls.
Regenerate and rebuild both binding files to adopt the owning client layout.
Message classes remain Google's generated classes in their normal namespaces.
Client methods return Asio awaitables. Unary and server-streaming methods accept
their single request by value; client-streaming and bidi methods accept only
`StreamCallOptions` and return an opened `TypedStream<Input, Output>` result.
Read through EOF and inspect `Finish` for the final RPC status.

Handler signatures follow the schema:

| Shape | Handler input | Handler return |
|---|---|---|
| Unary | `Request<Input>` | `Response<Output>` |
| Server streaming | `Request<Input>`, `TypedStream<Output, Input>` | `StreamCompletion` |
| Client streaming | `CallContext`, `TypedStream<Output, Input>` | `Response<Output>` |
| Bidirectional | `CallContext`, `TypedStream<Output, Input>` | `StreamCompletion` |

Requests and call contexts include metadata and the monotonic deadline.
Client-streaming handlers read requests and return the one response, without
calling `Write`. Server/bidi handlers write responses and return final status and
trailers, without calling `End` or `Finish`. Routing owns terminal response
flushing and cleanup. A stream must not survive its handler. Call
`SendHeaders(metadata)` before the first response write to set leading metadata.
For client streaming, response headers can be returned in `Response` instead.

C++ keywords and the `assert` and `NULL` macros receive a trailing underscore.
Message references use the C++ Protobuf generator's spelling, including
escapes of enclosing message names and collisions with Protobuf methods.
Method names that collide with another generated identifier gain `Rpc`
suffixes until unique. Reserved C++
underscore patterns are encoded as `Rpc_` followed by hexadecimal name bytes.
Wire procedure names always preserve the exact original Protobuf names.
Include guards have a path digest so files such as `foo-bar.proto` and
`foo_bar.proto` cannot shadow one another.
Generation reports colliding binding names or namespaces among the service
files in a single invocation, including collisions after C++ keyword escaping.

Schemas may use proto2, proto3, Editions 2023 or Editions 2024, with full or Lite
message classes. The plugin advertises its tested Editions range and rejects
unsupported editions before descriptor resolution. Field feature defaults and
overrides are handled by Google's C++ message generator. Lite classes support
binary payloads; see [Protobuf Lite](PROTOBUF_LITE.md) for JSON limitations.

Same-file and imported RPC message types use the namespace derived from their
defining file's Protobuf package. The Edition 2026 custom C++ namespace option
`(pb.file.cpp).namespace` requires Edition 2026 descriptor support in the plugin
as well as in `protoc`. C++ `protoc` 36.2 has that option, and the plugin's pinned
Go descriptor runtime, `google.golang.org/protobuf` v1.36.12, resolves files
through Edition 2024.
[Protobuf Edition 2026 namespace option](https://protobuf.dev/news/2026-07-13/#cpp-namespace)

Generated calls use the runtime's
transport-independent API: Connect, gRPC and gRPC-Web support all four shapes
over HTTP/2; Connect/gRPC-Web also support unary, server streaming and client
streaming over HTTP/1.1. Native gRPC and bidi require HTTP/2 and fail explicitly
on HTTP/1.1.

Validation includes exact golden output, malformed requests, unsupported options,
source path safety, deterministic output, keyword/name collisions, compilation
of imported/nested/optional messages, and calls through generated bindings for
all four RPC shapes, including a real loopback streaming client/server test.

```sh
go test -race ./...
go vet ./...
staticcheck ./...
cmake --build build
ctest --test-dir build --output-on-failure
```

## Protobuf 36 with a prebuilt runtime under ASan

On this machine, an ASan-instrumented Protobuf 36.1 generated message linked
against Homebrew's non-instrumented runtime crashes in
`TcParser::VerifyHasBitConsistency`, even in a standalone program that only
constructs and moves the message. No Connect code is needed to reproduce it.
Protobuf's `port_def.inc` switches its message globals representation when
`ABSL_HAVE_ADDRESS_SANITIZER` is set.

For this mixed build, use the upstream compatibility opt-out:

```sh
cmake -S . -B build-asan -DCONNECTCPP_SANITIZE=ON \
  -DCONNECTCPP_PROTOBUF_GLOBALS_COMPAT=ON
```

This retains ASan/UBSan instrumentation and selects the runtime-compatible
Protobuf globals representation. It is off by default: consistently instrumented
source builds of the dependencies should not silently inherit a compatibility
workaround intended for a prebuilt runtime.
It does not fix mismatched container annotations. CI builds Protobuf and the
target dependencies with ASan/UBSan; see [SANITIZERS.md](SANITIZERS.md).

## GET eligibility

Unary `NO_SIDE_EFFECTS` and `IDEMPOTENT` method options propagate into runtime
client calls and server registration. Only `NO_SIDE_EFFECTS` permits an opt-in
`CallOptions::use_get` request. Unannotated methods and merely idempotent methods
remain POST-only. Streaming methods do not expose GET. A generated binding test
executes an annotated method and verifies ineligible calls never reach transport.
See [GET.md](GET.md) for encoding, limits and usage.
