# Qualifying a ByteStream adapter

A `ByteStream` adapter supplies the HTTP body and metadata operations used by
the RPC runtime. The same contract tests run against the HTTP/1.1 and HTTP/2
adapters over TCP and TLS in both full and Protobuf Lite builds.

## Run the C++ qualification suite

Build with `BUILD_TESTING=ON` and run the qualification group in that build
directory. The group covers the bundled adapters, unary upload cleanup, and
the public metadata API. A full Protobuf build also runs protocol and typed RPC
budget cases. Run the group in a separate Lite build for the shared cases.

```sh
ctest --test-dir build --no-tests=error -L '^qualification$' --output-on-failure
```

## What the suite checks

| Scenario | Expected behavior |
| --- | --- |
| Server read cancellation | Cancel the pending body read through its Asio slot. Return `canceled` and leave the server response writable. |
| Closure observer cancellation | Cancel a pending `WaitClosed` without consuming request data or preventing the response. |
| Interrupted upload | Preserve the completed response body and trailers while the request writer still waits on backpressure. Interruption wakes the writer. |
| Explicit stream cancellation | Wake both a blocked response-header read and a blocked upload. The peer can read through its buffered data and observe closure. |
| Deadline expiry | Wake a pending response-header read with `deadline_exceeded`. The peer observes closure. |
| Last handle release | Dropping the unfinished client stream wakes the peer's closure observer. |
| Teardown | Close the transport and join both endpoint tasks within the watchdog bound. |

A single Asio cancellation slot targets one outstanding operation. The
suite binds each canceled operation to its own slot and allows that operation
to start before signaling it. HTTP/2 permits a server to stop an upload with
a NO_ERROR reset after sending a complete response. HTTP/1.1 must drain an
unread request or close the connection after the response before it can reuse
that connection. Both transports must preserve a response that has already
arrived. An HTTP/1.1 peer with full receive buffers may need the application
to read queued request data before the transport can observe the socket EOF.
[Asio cancellation](https://think-async.com/Asio/asio-1.36.0/doc/asio/overview/core/cancellation.html) · [RFC 9113 §8.1](https://www.rfc-editor.org/rfc/rfc9113.html#section-8.1) · [RFC 9112 §9.3](https://www.rfc-editor.org/rfc/rfc9112.html#section-9.3)

## Run it with another adapter

Compile `tests/byte_stream_contract.cc` into a GoogleTest target that links
`connectcpp::connectcpp`. Include `tests/byte_stream_contract.h` in the
adapter's test source and instantiate `connectrpc::test::ByteStreamContract`
with your factory.

```cpp
using connectrpc::test::ByteStreamAdapter;
using connectrpc::test::ByteStreamContract;

// OpenPair returns an awaitable Result<ByteStreamPair>.
INSTANTIATE_TEST_SUITE_P(
    CustomTransport, ByteStreamContract,
    testing::Values(ByteStreamAdapter{"Loopback", OpenPair}));
```

The factory receives the suite's single-threaded `asio::io_context`. Start
the adapter's transport I/O and return a client and server end once the
request headers are sent. Keep the request body open and limit buffers so
a one-megabyte upload waits if the server stops reading. Keep underlying
transport state separate from the returned endpoint handles. The cleanup
callback must stop the underlying I/O as needed and join both transport
tasks. Call `ReadHeaders` once for an initial header block, then read the
body through EOF before retrieving trailers.

Return ordinary operation failures as `Status` or `Result` values. A
transport's `Cancel` operation must wake blocked reads and writes.
`UnaryByteStream` also guards the exchange against an adapter throwing:
it cancels at most once, joins the upload and retains the value outcome
before leaving the exchange.
