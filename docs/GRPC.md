# gRPC over HTTP/2

The runtime supports all four gRPC RPC shapes through the same generated clients
and registered handlers used for Connect. Set `protocol = Protocol::kGrpc` on
`CallOptions` for unary calls or `StreamCallOptions` for streaming calls.

```cpp
connectrpc::Client client({}, stream_exchange);
connectrpc::CallOptions unary;
unary.protocol = connectrpc::Protocol::kGrpc;
auto response = co_await client.Unary<RequestMessage, ResponseMessage>(
    "/example.Service/Call", request, unary);

connectrpc::StreamCallOptions streaming;
streaming.protocol = connectrpc::Protocol::kGrpc;
auto opened = co_await client.BidiStream<RequestMessage, ResponseMessage>(
    "/example.Service/Chat", streaming);
```

The stream exchange must open an HTTP/2 byte stream, add `:scheme` and
`:authority`, and apply the call deadline. gRPC unary requires this exchange;
the optional whole-body `UnaryExchange` is only used for Connect unary.
`Server::HandleHttpStream` detects the protocol from content type and routes
both unary and streaming requests. No service regeneration is required to
switch protocols. See GRPC_WEB.md for binary/text gRPC-Web support.

Protobuf and JSON codecs, identity and per-message gzip compression, custom
metadata, duplicate binary metadata, and typed error details are supported.
Timeouts use gRPC units and bounded decimal fields. Status messages preserve
malformed percent escapes while decoding valid ones. Typed errors use a private
protobuf schema wire-compatible with `google.rpc.Status`; applications do not
need a second generated `google.rpc.Status` class.

gRPC terminal status is decoded from HTTP trailers, or initial headers when the
response has neither data nor a later trailer block. A misplaced initial status
cannot override the actual trailers. `ByteStream::ReadTrailers` exposes trailers
after body EOF without waiting for the outgoing request. This lets early
responses finish while an upload is blocked. Unary uploads and reads progress
concurrently, and the upload task is joined before the call returns.

The historical `ConnectMessageStream` class handles all three protocols. Its selected
protocol changes terminal framing; `TypedStream` and generated method signatures
stay the same. Read through EOF, then check `Finish` for final RPC status.
Client-streaming responses remain provisional until successful completion.

## Metadata limits

`StreamLimits::max_application_metadata_bytes` optionally bounds the custom
metadata in each gRPC and gRPC-Web initial or trailing block. It counts each
field's name, encoded value, and 32 bytes of overhead. Pass already-encoded
Base64 strings for `-bin` values. Their full encoded lengths, including any
padding, count against the budget. Repeated fields count separately. Incoming
comma-joined binary fields count as separate entries after splitting. Status,
its encoded details, and protocol headers use the terminal or transport
budgets. Request `user-agent` remains visible to handlers and counts toward
the HTTP metadata limit. gRPC-Web request `x-user-agent` and `x-grpc-web`
also count toward the HTTP limit. An unset application budget adds no new
limit.

For typed streaming calls, set the application budget in `send_limits` for
outgoing metadata and `limits` for incoming metadata. For unary gRPC and
gRPC-Web, set `CallOptions::max_application_metadata_bytes` for both directions.
Servers use `StreamServerOptions::limits` for request metadata and
`send_limits` for response metadata. These checks apply before advancing an
outgoing RPC operation or giving the accepted request metadata to a handler.

Set `StreamCallOptions::max_wire_metadata_bytes` to pass a distinct HTTP
metadata limit to a custom stream exchange through `TransportOptions`. If
omitted, the exchange receives the existing `limits.max_metadata_bytes`
value. Configure bundled persistent HTTP wire limits on the transport
itself. The persistent HTTP/2 engine counts every field, including
protocol fields and authority, with the same 32-byte overhead independently
of HPACK compression. The older
whole-message `Http2Session` counts field names and values without the
per-field overhead. `StreamLimits::max_metadata_bytes` also bounds protocol
terminal records. A local budget rejection uses `resource_exhausted` and
names the application metadata, gRPC terminal block, or HTTP metadata limit.

Use application budgets to bound the metadata a service accepts, independently
of the transport's capacity for a complete field section. These local policies
require no coordination with peers.

Rebuild the SDK and consumers together when adopting these option structures.
Direct low-level helper calls can use the default `StreamLimits` argument.
Update explicit function-pointer types to include `const StreamLimits&` and
pass the limits when calling through the pointer. Use `{}` for default limits
and leave the application and wire overrides unset for the default budgets.

```cpp
using EncodeRequest = connectrpc::Result<connectrpc::Metadata> (*)(
    const connectrpc::StreamingRequest&, const connectrpc::StreamLimits&);
EncodeRequest encode = &connectrpc::EncodeGrpcRequest;
auto headers = encode(request, {});
```

See the header accounting rules in the [gRPC HTTP/2 specification](https://github.com/grpc/grpc/blob/master/doc/PROTOCOL-HTTP2.md)
and [RFC 9113, section 6.5.2](https://www.rfc-editor.org/rfc/rfc9113.html#section-6.5.2).

The pinned official profile passes 1,084 client and 876 server cases, with no
skip patterns. Local TCP/TLS tests also exercise all streaming shapes, unary
JSON/protobuf and gzip combinations, large bodies, error details and misplaced
status headers with separate leading/trailing metadata. See CONFORMANCE.md for
the tested capability matrix and verification boundaries.

Protocol references: [gRPC HTTP/2 specification](https://github.com/grpc/grpc/blob/master/doc/PROTOCOL-HTTP2.md)
and [HTTP fallback status mapping](https://github.com/grpc/grpc/blob/master/doc/http-grpc-status-mapping.md).
