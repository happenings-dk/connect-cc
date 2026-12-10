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
go build -mod=readonly -o bin/protoc-gen-connect-cpp ./cmd/protoc-gen-connect-cpp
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

Schemas may use proto2, proto3, or Protobuf Editions 2023, 2024 and 2026, with
full or Lite message classes. The plugin advertises its supported Editions
range and rejects editions outside it before descriptor resolution. Google's
C++ message generator handles field defaults and feature overrides. Lite
classes support binary payloads. [Protobuf Lite](PROTOBUF_LITE.md)

RPC message types use the C++ namespace of their defining file. The default
comes from the Protobuf package. For Edition 2026, the generator also reads
`(pb.file.cpp).namespace` from each defining file. The generator uses the
pinned Go descriptor library `google.golang.org/protobuf` v1.37.0-rc.1 for
Edition 2026 descriptors.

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
go test -mod=readonly -race ./...
go vet -mod=readonly ./...
cmake --build build
ctest --test-dir build --output-on-failure
```

Run the CI version of Staticcheck in a checkout before extracting the C++
dependencies into `vendor/`.

```sh
go run honnef.co/go/tools/cmd/staticcheck@v0.8.1 ./...
```

## Protobuf Edition 2026 messages

Use the alternate source build's Protobuf 37.0 compiler, headers and C++
runtime. The repository fixture sets separate C++ namespaces for messages
defined in the service file and in an imported file. Its imported message
uses `export message` for cross-file visibility. [Service schema](../tests/proto2026/test/v2026/service.proto) ·
[Imported schema](../tests/proto2026/test/v2026/types.proto) ·
[Protobuf Edition 2026 announcement](https://protobuf.dev/news/2026-07-13/)

Generate the C++ messages and Connect bindings from the repository checkout
after installing the Linux source SDK.

```sh
deps="$PWD/build-source/deps"
sdk="$PWD/build-source/install"
out="$PWD/build-source/edition-2026"
mkdir -p "$out"
"$deps/bin/protoc" --proto_path=tests/proto2026 --proto_path="$deps/include" \
  --cpp_out="$out" \
  --plugin="protoc-gen-connect-cpp=$sdk/bin/protoc-gen-connect-cpp" \
  --connect-cpp_out="$out" test/v2026/service.proto test/v2026/types.proto
```

Compile the generated `.pb.cc` and `.connect.cc` files and link the matching
SDK. The fixture's client and handler live in `connectrpc::generated::test::v2026`.
`EditionClient::Exchange` accepts `connectcpp_fixture::local::Local` and returns
a response containing `connectcpp_fixture::payload::Imported`. Its procedure path is
`/test.v2026.Edition/Exchange`, derived from the Protobuf package and service
names. Connect HTTP uses `Connect-Protocol-Version: 1`.
[Generated API](#generated-api) · [Connect protocol reference](https://connectrpc.com/docs/protocol/#unary-request)

The Linux Full SDK passed generated unary round trips with binary Protobuf and
JSON. The Linux Lite SDK passed the binary round trip. For Lite message
generation, replace `--cpp_out="$out"` with `--cpp_out="lite:$out"` and link the
matching Lite SDK. [Qualification test](../tests/edition_2026_test.cc) ·
[Protobuf Lite](PROTOBUF_LITE.md)

The source build's gRPC comparison harness also generates Edition 2026 bindings.
It uses the first-party `protoc-gen-connectcpp-grpc` with `--grpc_out`, pairing
the upstream gRPC 1.86.0 C++ emitter with Protobuf 37.0's C++ name resolution.
The stock gRPC 1.86.0 `grpc_cpp_plugin` supports schemas through Edition 2024.
[Comparison benchmark](../benchmarks/README.md)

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
