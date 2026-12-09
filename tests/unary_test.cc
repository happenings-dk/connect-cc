#include "connectrpc/unary.h"

#include <asio/as_tuple.hpp>
#include <asio/bind_cancellation_slot.hpp>
#include <asio/cancellation_signal.hpp>
#include <asio/co_spawn.hpp>
#include <asio/error.hpp>
#include <asio/io_context.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <asio/system_error.hpp>
#include <asio/this_coro.hpp>
#include <asio/use_awaitable.hpp>
#include <stdexcept>
#include <vector>

#include "connectrpc/rpc.h"
#include "connectrpc/streaming_protocol.h"
#include "connectrpc/transport.h"
#include "google/protobuf/wrappers.pb.h"
#include "gtest/gtest.h"
#include "recording_byte_stream.h"

namespace connectrpc {
namespace {
using Text = google::protobuf::StringValue;
TEST(Compression, ConnectPreferenceIncludesPostGetAndStreaming) {
  struct Case {
    const char* accept;
    bool gzip;
  };
  const Case cases[] = {{"identity, gzip", false},
                        {"gzip, identity", true},
                        {"br, identity, gzip", false},
                        {"br, gzip, identity", true},
                        {" identity , gzip ", false},
                        {"gzip", true},
                        {"br", false},
                        {"identity", false}};
  for (bool compressed : {false, true}) {
    for (const auto& test : cases) {
      SCOPED_TRACE(test.accept);
      for (bool get : {false, true}) {
        CallOptions options;
        options.compress = compressed;
        options.use_get = get;
        auto wire = EncodeUnaryRequest("/test.Service/Echo", "payload", options,
                                       {Idempotency::kNoSideEffects});
        ASSERT_TRUE(wire.ok());
        for (auto& [name, value] : wire.value()->headers)
          if (name == "accept-encoding") value = test.accept;
        auto request = DecodeUnaryRequest(*wire.value(), 1024);
        ASSERT_TRUE(request.ok()) << request.status().message;
        EXPECT_EQ(request.value()->accept_gzip, test.gzip);
        std::erase_if(wire.value()->headers, [](const auto& field) {
          return field.first == "accept-encoding";
        });
        request = DecodeUnaryRequest(*wire.value(), 1024);
        ASSERT_TRUE(request.ok());
        EXPECT_EQ(request.value()->accept_gzip, compressed);
      }
      StreamingRequest input;
      input.procedure = "/test.Service/Echo";
      input.gzip = compressed;
      auto headers = EncodeStreamingRequest(input);
      ASSERT_TRUE(headers.ok());
      for (auto& [name, value] : *headers.value())
        if (name == "connect-accept-encoding") value = test.accept;
      auto request = DecodeStreamingRequest(*headers.value());
      ASSERT_TRUE(request.ok());
      EXPECT_EQ(request.value()->accept_gzip, test.gzip);
      std::erase_if(*headers.value(), [](const auto& field) {
        return field.first == "connect-accept-encoding";
      });
      request = DecodeStreamingRequest(*headers.value());
      ASSERT_TRUE(request.ok());
      EXPECT_EQ(request.value()->accept_gzip, compressed);
    }
  }
}
TEST(Compression, GrpcAcceptEncodingRemainsACapabilityList) {
  for (Protocol protocol : {Protocol::kGrpc, Protocol::kGrpcWeb}) {
    StreamingRequest input;
    input.procedure = "/test.Service/Echo";
    input.protocol = protocol;
    auto headers = EncodeStreamingRequest(input);
    ASSERT_TRUE(headers.ok());
    for (auto& [name, value] : *headers.value())
      if (name == "grpc-accept-encoding") value = "identity, gzip";
    auto request = DecodeStreamingRequest(*headers.value());
    ASSERT_TRUE(request.ok());
    EXPECT_TRUE(request.value()->accept_gzip);
  }
}
TEST(Unary, ErrorDetailsRoundTrip) {
  Status status{Code::kPermissionDenied,
                "quotes \" and unicode 🌍",
                {{"example.Detail", std::string("\0\xff", 2)}}};
  auto json = EncodeError(status);
  ASSERT_TRUE(json.ok());
  auto decoded = DecodeError(*json.value());
  ASSERT_TRUE(decoded.ok());
  EXPECT_EQ(decoded.value()->status.code, status.code);
  EXPECT_EQ(decoded.value()->status.message, status.message);
  ASSERT_EQ(decoded.value()->status.details.size(), 1);
  EXPECT_EQ(decoded.value()->status.details.front().value,
            status.details.front().value);
  EXPECT_TRUE(DecodeError("{}").ok());
  EXPECT_TRUE(DecodeError("{\"code\":null}").ok());
  EXPECT_FALSE(DecodeError("{\"code\":\"internal\",\"details\":[{\"type\":"
                           "\"x\",\"value\":\"!\"}]}")
                   .ok());
}
TEST(Unary, HttpFallbackAndMetadataSurviveErrors) {
  auto decoded = DecodeUnaryResponse({0,
                                      {{":status", "503"},
                                       {"content-type", "text/html"},
                                       {"request-id", "123"},
                                       {"trailer-cost", "5"}},
                                      "<html>bad gateway</html>"},
                                     Codec::kProtobuf, 1024);
  EXPECT_EQ(decoded.status.code, Code::kUnavailable);
  ASSERT_EQ(decoded.headers.size(), 1);
  ASSERT_EQ(decoded.trailers.size(), 1);
  EXPECT_EQ(decoded.trailers.front().first, "cost");
  auto response = EncodeUnaryResponse(
      {{Code::kInvalidArgument, "bad request", {}}, "", {}, {{"cost", "7"}}},
      Codec::kProtobuf, true);
  ASSERT_TRUE(response.ok());
  decoded =
      DecodeUnaryResponse(std::move(*response.value()), Codec::kProtobuf, 1024);
  EXPECT_EQ(decoded.status.code, Code::kInvalidArgument);
  EXPECT_EQ(decoded.status.message, "bad request");
  EXPECT_EQ(decoded.trailers.front().second, "7");
}
TEST(Unary, UnknownErrorCodesUseHttpFallbackAndPreserveMessage) {
  for (std::string json :
       {R"({"message":"oops"})", R"({"code":null,"message":"oops"})",
        R"({"code":"future_code","message":"oops"})"}) {
    auto response = DecodeUnaryResponse(
        {0, {{":status", "503"}, {"content-type", "application/json"}}, json},
        Codec::kProtobuf, 1024);
    EXPECT_EQ(response.status.code, Code::kUnavailable);
    EXPECT_EQ(response.status.message, "oops");
  }
  auto known = DecodeError(R"({"code":"unknown"})", Code::kUnavailable);
  ASSERT_TRUE(known.ok());
  EXPECT_EQ(known.value()->status.code, Code::kUnknown);
}
TEST(Unary, RequestedGzipIncludesEmptyMessages) {
  CallOptions options;
  options.compress = true;
  auto encoded = EncodeUnaryRequest("/test/Echo", "", options);
  ASSERT_TRUE(encoded.ok());
  EXPECT_FALSE(encoded.value()->body.empty());
  auto decoded = DecodeUnaryRequest(std::move(*encoded.value()), 1024);
  ASSERT_TRUE(decoded.ok());
  EXPECT_TRUE(decoded.value()->payload.empty());
}
TEST(Unary, CompressionAndMetadataRoundTrip) {
  CallOptions options;
  options.compress = true;
  options.headers = {
      {"x-value", "one"}, {"x-value", "two"}, {"trace-bin", "YQ"}};
  options.transport.deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(1);
  auto request = EncodeUnaryRequest("/test.Service/Echo",
                                    std::string(10000, 'x'), options);
  ASSERT_TRUE(request.ok());
  auto decoded = DecodeUnaryRequest(std::move(*request.value()), 10000);
  ASSERT_TRUE(decoded.ok()) << decoded.status().message;
  EXPECT_EQ(decoded.value()->payload, std::string(10000, 'x'));
  EXPECT_TRUE(decoded.value()->accept_gzip);
  EXPECT_EQ(decoded.value()->headers, options.headers);
}
TEST(Unary, ConcatenatedGzipRequestAndResponse) {
  for (Codec codec : {Codec::kProtobuf, Codec::kJson}) {
    Text input;
    input.set_value("multiple gzip members");
    auto payload = EncodeMessage(input, codec);
    ASSERT_TRUE(payload.ok());
    const size_t middle = payload.value()->size() / 2;
    auto first = Gzip(payload.value()->substr(0, middle));
    auto second = Gzip(payload.value()->substr(middle));
    ASSERT_TRUE(first.ok());
    ASSERT_TRUE(second.ok());
    CallOptions options;
    options.codec = codec;
    options.compress = true;
    auto request = EncodeUnaryRequest("/test.Service/Echo", "", options);
    ASSERT_TRUE(request.ok());
    request.value()->body = *first.value() + *second.value();
    auto decoded = DecodeUnaryRequest(std::move(*request.value()), 1024);
    ASSERT_TRUE(decoded.ok()) << decoded.status().message;
    EXPECT_EQ(decoded.value()->payload, *payload.value());
    auto response =
        EncodeUnaryResponse({{}, *payload.value(), {}, {}}, codec, true);
    ASSERT_TRUE(response.ok());
    response.value()->body = *first.value() + *second.value();
    auto returned =
        DecodeUnaryResponse(std::move(*response.value()), codec, 1024);
    ASSERT_TRUE(returned.status.ok()) << returned.status.message;
    Text output;
    ASSERT_TRUE(DecodeMessage(returned.payload, codec, output).ok());
    EXPECT_EQ(output.value(), input.value());
  }
}
TEST(Unary, ReservedHeadersAndBadBinaryMetadataRejected) {
  for (Metadata headers :
       {Metadata{{"content-type", "text/plain"}},
        Metadata{{"connect-timeout-ms", "123"}}, Metadata{{"value-bin", "!"}},
        Metadata{{"Uppercase", "x"}}}) {
    CallOptions options;
    options.headers = std::move(headers);
    EXPECT_FALSE(EncodeUnaryRequest("/test/Echo", "", options).ok());
  }
}
TEST(Unary, TimeoutsAndDuplicateSingletons) {
  for (std::string value : {"", "0", "-1", "+1", "1.0", "10000000000", "1x"}) {
    auto request = EncodeUnaryRequest("/test/Echo", "", {});
    ASSERT_TRUE(request.ok());
    request.value()->headers.emplace_back("connect-timeout-ms", value);
    auto decoded = DecodeUnaryRequest(std::move(*request.value()), 1024);
    EXPECT_FALSE(decoded.ok());
    if (value == "0") EXPECT_EQ(decoded.status().code, Code::kDeadlineExceeded);
  }
  auto request = EncodeUnaryRequest("/test/Echo", "", {});
  request.value()->headers.emplace_back("content-type", "application/json");
  EXPECT_FALSE(DecodeUnaryRequest(std::move(*request.value()), 1024).ok());
}
TEST(Unary, JsonContentTypeParameters) {
  EXPECT_TRUE(
      ParseUnaryContentType("application/json; ignored=\"x; charset=latin-1\"")
          .ok());
  EXPECT_TRUE(
      ParseUnaryContentType("Application/JSON; charset=\"UTF-8\"; other=value")
          .ok());
  EXPECT_FALSE(ParseUnaryContentType("application/json; charset=latin-1").ok());
  EXPECT_TRUE(ParseUnaryContentType("application/proto; charset=latin-1").ok());
}
TEST(Unary, EmptyGzipBodyIsNotDecompressed) {
  auto request = EncodeUnaryRequest("/test/Echo", "", {});
  request.value()->headers.emplace_back("content-encoding", "gzip");
  EXPECT_TRUE(DecodeUnaryRequest(std::move(*request.value()), 1024).ok());
}
TEST(Rpc, TypedRoundTripAndErrorsForBothCodecs) {
  for (Codec codec : {Codec::kProtobuf, Codec::kJson}) {
    asio::io_context loop;
    Server server;
    ASSERT_TRUE(
        (server.RegisterUnary<Text, Text>(
             "/test.Service/Echo",
             [](Request<Text> request) -> asio::awaitable<Response<Text>> {
               Response<Text> response;
               response.headers = request.headers;
               response.trailers = {{"cost", "1"}};
               if (request.message.value() == "error") {
                 response.status = {Code::kPermissionDenied,
                                    "denied",
                                    {{"example.Empty", ""}}};
               } else
                 response.message = std::move(request.message);
               co_return response;
             }))
            .ok());
    Client client([&server](HttpMessage request, TransportOptions options)
                      -> asio::awaitable<Result<HttpMessage>> {
      co_return Result<HttpMessage>(
          co_await server.Handle(std::move(request), options.max_body_bytes));
    });
    int completed = 0;
    for (std::string value : {"hello", "error"}) {
      Text input;
      input.set_value(value);
      CallOptions options;
      options.codec = codec;
      options.compress = true;
      options.headers = {{"request-id", "123"}};
      asio::co_spawn(
          loop, client.Unary<Text, Text>("/test.Service/Echo", input, options),
          [&completed, value](auto exception, Response<Text> response) {
            EXPECT_FALSE(exception);
            EXPECT_EQ(response.headers, (Metadata{{"request-id", "123"}}));
            EXPECT_EQ(response.trailers, (Metadata{{"cost", "1"}}));
            if (value == "error") {
              EXPECT_EQ(response.status.code, Code::kPermissionDenied);
              EXPECT_FALSE(response.message);
              EXPECT_EQ(response.status.details.size(), 1);
            } else {
              ASSERT_TRUE(response.status.ok()) << response.status.message;
              ASSERT_TRUE(response.message);
              EXPECT_EQ(response.message->value(), value);
            }
            ++completed;
          });
    }
    loop.run();
    EXPECT_EQ(completed, 2);
  }
}
TEST(Rpc, RejectsUnsupportedMediaTypeWithoutCallingHandler) {
  asio::io_context loop;
  Server server;
  auto request = EncodeUnaryRequest("/test/Echo", "", {});
  for (auto& [name, value] : request.value()->headers) {
    if (name == "content-type") value = "application/json; charset=latin-1";
  }
  bool done = false;
  asio::co_spawn(loop, server.Handle(std::move(*request.value())),
                 [&done](auto exception, HttpMessage response) {
                   EXPECT_FALSE(exception);
                   EXPECT_EQ(response.headers.front().second, "415");
                   done = true;
                 });
  loop.run();
  EXPECT_TRUE(done);
}
[[noreturn]] void ThrowExchangeError(asio::error_code error) {
  if (error) throw asio::system_error(error, "transport implementation");
  throw std::runtime_error("unexpected failure");
}
template <typename T>
asio::awaitable<Result<T>> FailExchangeAfterSuspension(asio::error_code error) {
  co_await asio::post(asio::use_awaitable);
  ThrowExchangeError(error);
}
TEST(Rpc, ExchangeExceptionsBecomeStatusesAcrossClientPaths) {
  const struct {
    asio::error_code error;
    Code code;
  } cases[] = {{asio::error::operation_aborted, Code::kCanceled},
               {asio::error::connection_reset, Code::kUnavailable},
               {{}, Code::kInternal}};
  for (const auto& test : cases) {
    for (bool synchronous : {false, true}) {
      SCOPED_TRACE(test.error.message());
      SCOPED_TRACE(synchronous);
      asio::io_context loop;
      UnaryExchange unary = [&](HttpMessage, TransportOptions) {
        if (synchronous) ThrowExchangeError(test.error);
        return FailExchangeAfterSuspension<HttpMessage>(test.error);
      };
      StreamExchange stream = [&](Metadata, TransportOptions) {
        if (synchronous) ThrowExchangeError(test.error);
        return FailExchangeAfterSuspension<std::shared_ptr<ByteStream>>(
            test.error);
      };
      Client direct(unary);
      Client over_stream({}, stream);
      int completed = 0;
      auto check_status = [&](const Status& status) {
        EXPECT_EQ(status.code, test.code);
        EXPECT_EQ(status.message,
                  test.error ? test.error.message()
                             : "unexpected transport exchange failure");
        ++completed;
      };
      auto check_unary = [&](auto exception, Response<Text> response) {
        EXPECT_FALSE(exception);
        EXPECT_FALSE(response.message);
        check_status(response.status);
      };
      asio::co_spawn(loop, direct.Unary<Text, Text>("/test/Echo", Text{}),
                     check_unary);
      for (Protocol protocol :
           {Protocol::kConnect, Protocol::kGrpc, Protocol::kGrpcWeb}) {
        CallOptions options;
        options.protocol = protocol;
        asio::co_spawn(
            loop, over_stream.Unary<Text, Text>("/test/Echo", Text{}, options),
            check_unary);
      }
      asio::co_spawn(loop, over_stream.BidiStream<Text, Text>("/test/Chat"),
                     [&](auto exception, Result<TypedStream<Text, Text>> result) {
                       EXPECT_FALSE(exception);
                       check_status(result.status());
                     });
      loop.run();
      EXPECT_EQ(completed, 5);
    }
  }
}
TEST(Rpc, StreamExchangeRejectsNullByteStream) {
  asio::io_context loop;
  Client client({}, [](Metadata, TransportOptions)
                        -> asio::awaitable<Result<std::shared_ptr<ByteStream>>> {
    co_return Result<std::shared_ptr<ByteStream>>(std::shared_ptr<ByteStream>{});
  });
  int completed = 0;
  CallOptions options;
  options.protocol = Protocol::kGrpc;
  asio::co_spawn(loop, client.Unary<Text, Text>("/test/Echo", Text{}, options),
                 [&](auto exception, Response<Text> response) {
                   EXPECT_FALSE(exception);
                   EXPECT_EQ(response.status.code, Code::kFailedPrecondition);
                   ++completed;
                 });
  asio::co_spawn(loop, client.BidiStream<Text, Text>("/test/Chat"),
                 [&](auto exception, Result<TypedStream<Text, Text>> result) {
                   EXPECT_FALSE(exception);
                   EXPECT_EQ(result.status().code, Code::kFailedPrecondition);
                   ++completed;
                 });
  loop.run();
  EXPECT_EQ(completed, 2);
}
TEST(Rpc, GrpcApplicationMetadataBudgetAtTypedClientBoundary) {
  for (Protocol protocol : {Protocol::kGrpc, Protocol::kGrpcWeb}) {
    asio::io_context loop;
    StreamingResponse reply;
    reply.protocol = protocol;
    reply.headers = {{"data-bin", "AQIDBA=="}};
    auto wire = EncodeStreamingResponse(reply);
    ASSERT_TRUE(wire.ok());
    std::vector<size_t> wire_limits;
    Client client({},
                  [&](Metadata, TransportOptions options)
                      -> asio::awaitable<Result<std::shared_ptr<ByteStream>>> {
                    wire_limits.push_back(options.max_metadata_bytes);
                    co_return Result<std::shared_ptr<ByteStream>>(
                        std::make_shared<test::RecordingByteStream>(
                            loop.get_executor(), *wire.value()));
                  });
    auto run = [&]() -> asio::awaitable<void> {
      constexpr size_t kEncodedFieldSize = 32 + 8 + 4;
      constexpr auto kApplicationLimit =
          "gRPC application metadata exceeds limit";
      CallOptions unary;
      unary.protocol = protocol;
      unary.headers = {{"data-bin", "AQI="}};
      unary.max_application_metadata_bytes = kEncodedFieldSize - 1;
      auto rejected =
          co_await client.Unary<Text, Text>("/test/Echo", {}, unary);
      EXPECT_EQ(rejected.status.code, Code::kResourceExhausted);
      EXPECT_EQ(rejected.status.message, kApplicationLimit);
      EXPECT_TRUE(wire_limits.empty());

      unary.max_application_metadata_bytes = kEncodedFieldSize;
      unary.transport.max_metadata_bytes = 513;
      auto response =
          co_await client.Unary<Text, Text>("/test/Echo", {}, unary);
      EXPECT_EQ(response.status.code, Code::kResourceExhausted);
      EXPECT_EQ(response.status.message, kApplicationLimit);

      StreamCallOptions stream;
      stream.protocol = protocol;
      stream.headers = unary.headers;
      stream.send_limits.max_application_metadata_bytes = kEncodedFieldSize - 1;
      stream.limits.max_application_metadata_bytes = kEncodedFieldSize;
      stream.limits.max_metadata_bytes = 321;
      stream.max_wire_metadata_bytes = 514;
      auto refused =
          co_await client.BidiStream<Text, Text>("/test/Chat", stream);
      EXPECT_EQ(refused.status().message, kApplicationLimit);
      EXPECT_EQ(wire_limits, (std::vector<size_t>{513}));

      stream.send_limits.max_application_metadata_bytes = kEncodedFieldSize;
      auto opened =
          co_await client.BidiStream<Text, Text>("/test/Chat", stream);
      EXPECT_TRUE(opened.ok()) << opened.status().message;
      if (!opened.ok()) co_return;
      auto headers = co_await opened.value()->ReadHeaders();
      EXPECT_EQ(headers.status().code, Code::kResourceExhausted);
      EXPECT_EQ(headers.status().message, kApplicationLimit);
      EXPECT_EQ(wire_limits, (std::vector<size_t>{513, 514}));

      stream.max_wire_metadata_bytes.reset();
      auto defaulted =
          co_await client.BidiStream<Text, Text>("/test/Chat", stream);
      EXPECT_TRUE(defaulted.ok()) << defaulted.status().message;
      EXPECT_EQ(wire_limits, (std::vector<size_t>{513, 514, 321}));
    };
    bool completed = false;
    asio::co_spawn(loop, run(), [&](auto exception) {
      EXPECT_FALSE(exception);
      completed = true;
    });
    loop.run();
    EXPECT_TRUE(completed);
  }
}
TEST(Rpc, GrpcWebApplicationMetadataBudgetRejectsBeforeHandler) {
  asio::io_context loop;
  Server server;
  size_t invocations = 0;
  auto registered = server.RegisterBidiStream<Text, Text>(
      "/test/Chat",
      [&](CallContext,
          TypedStream<Text, Text>) -> asio::awaitable<StreamCompletion> {
        ++invocations;
        co_return StreamCompletion{};
      });
  ASSERT_TRUE(registered.ok());
  StreamingRequest request;
  request.protocol = Protocol::kGrpcWeb;
  request.procedure = "/test/Chat";
  request.headers = {{"data-bin", "AQI="}};
  auto headers = EncodeStreamingRequest(request);
  ASSERT_TRUE(headers.ok());
  auto adapter = std::make_shared<test::RecordingByteStream>(
      loop.get_executor(), std::move(*headers.value()));
  StreamServerOptions options;
  options.limits.max_application_metadata_bytes = 43;
  options.send_limits.max_application_metadata_bytes = 0;
  bool completed = false;
  asio::co_spawn(loop, server.HandleHttpStream(adapter, options),
                 [&](auto exception, Status status) {
                   EXPECT_FALSE(exception);
                   EXPECT_TRUE(status.ok()) << status.message;
                   completed = true;
                 });
  loop.run();
  ASSERT_TRUE(completed);
  EXPECT_EQ(invocations, 0);
  EXPECT_EQ(adapter->header_reads, 1);
  StreamingDecoder decoder(true, false, {}, Protocol::kGrpcWeb);
  std::string_view body = adapter->response.body;
  auto next = decoder.ReadOne(body);
  ASSERT_TRUE(next.ok());
  EXPECT_FALSE(next.value()->has_value());
  EXPECT_TRUE(body.empty());
  auto final = decoder.Finish();
  ASSERT_TRUE(final.ok());
  EXPECT_EQ(final.value()->status.code, Code::kResourceExhausted);
  EXPECT_EQ(final.value()->status.message,
            "gRPC application metadata exceeds limit");
}
TEST(Rpc, ExchangeFailureValuesPreserveStatusDetails) {
  asio::io_context loop;
  const Status denied{Code::kPermissionDenied,
                      "authentication denied by HTTP adapter",
                      {{"example.Detail", "response details"}}};
  Client client(
      [&](HttpMessage, TransportOptions) -> asio::awaitable<Result<HttpMessage>> {
        co_return Result<HttpMessage>(denied);
      },
      [&](Metadata, TransportOptions)
          -> asio::awaitable<Result<std::shared_ptr<ByteStream>>> {
        co_return Result<std::shared_ptr<ByteStream>>(denied);
      });
  int completed = 0;
  auto check = [&](const Status& status) {
    EXPECT_EQ(status.code, denied.code);
    EXPECT_EQ(status.message, denied.message);
    ASSERT_EQ(status.details.size(), 1);
    EXPECT_EQ(status.details.front().type, denied.details.front().type);
    EXPECT_EQ(status.details.front().value, denied.details.front().value);
    ++completed;
  };
  asio::co_spawn(loop, client.Unary<Text, Text>("/test/Echo", Text{}),
                 [&](auto exception, Response<Text> response) {
                   EXPECT_FALSE(exception);
                   check(response.status);
                 });
  asio::co_spawn(loop, client.BidiStream<Text, Text>("/test/Chat"),
                 [&](auto exception, Result<TypedStream<Text, Text>> result) {
                   EXPECT_FALSE(exception);
                   check(result.status());
                 });
  loop.run();
  EXPECT_EQ(completed, 2);
}
TEST(Rpc, UnaryExchangeInheritsCallerCancellation) {
  asio::io_context loop;
  asio::cancellation_signal cancel;
  bool waiting = false;
  bool completed = false;
  Client client([&](HttpMessage, TransportOptions)
                    -> asio::awaitable<Result<HttpMessage>> {
    auto executor = co_await asio::this_coro::executor;
    EXPECT_EQ(executor, loop.get_executor());
    asio::steady_timer timer(executor, std::chrono::seconds(3));
    waiting = true;
    co_await timer.async_wait(asio::use_awaitable);
    co_return Result<HttpMessage>{};
  });
  asio::co_spawn(
      loop, client.Unary<Text, Text>("/test/Echo", Text{}),
      asio::bind_cancellation_slot(
          cancel.slot(), [&](auto exception, Response<Text> response) {
            EXPECT_FALSE(exception);
            EXPECT_EQ(response.status.code, Code::kCanceled);
            EXPECT_EQ(response.status.message,
                      asio::error::make_error_code(asio::error::operation_aborted)
                          .message());
            completed = true;
          }));
  loop.poll();
  ASSERT_TRUE(waiting);
  EXPECT_FALSE(completed);
  cancel.emit(asio::cancellation_type::all);
  loop.run();
  EXPECT_TRUE(completed);
}
TEST(Rpc, MinimumDeadlinesFailBeforeTransport) {
  asio::io_context loop;
  int exchanges = 0;
  Client client(
      [&](HttpMessage, TransportOptions) -> asio::awaitable<Result<HttpMessage>> {
        ++exchanges;
        co_return Result<HttpMessage>{};
      },
      [&](Metadata, TransportOptions)
          -> asio::awaitable<Result<std::shared_ptr<ByteStream>>> {
        ++exchanges;
        co_return Result<std::shared_ptr<ByteStream>>{};
      });
  CallOptions unary;
  StreamCallOptions stream;
  unary.transport.deadline = stream.deadline =
      (std::chrono::steady_clock::time_point::min)();
  int completed = 0;
  asio::co_spawn(loop, client.Unary<Text, Text>("/test/Echo", Text{}, unary),
                 [&](auto exception, Response<Text> response) {
                   EXPECT_FALSE(exception);
                   EXPECT_EQ(response.status.code, Code::kDeadlineExceeded);
                   ++completed;
                 });
  asio::co_spawn(loop, client.BidiStream<Text, Text>("/test/Chat", stream),
                 [&](auto exception, Result<TypedStream<Text, Text>> result) {
                   EXPECT_FALSE(exception);
                   EXPECT_EQ(result.status().code, Code::kDeadlineExceeded);
                   ++completed;
                 });
  loop.run();
  EXPECT_EQ(completed, 2);
  EXPECT_EQ(exchanges, 0);
}
TEST(Rpc, DeadlineCancelsAndJoinsHandler) {
  asio::io_context loop;
  Server server;
  bool canceled = false;
  ASSERT_TRUE(
      (server.RegisterUnary<Text, Text>(
           "/test/Slow",
           [&canceled](Request<Text>) -> asio::awaitable<Response<Text>> {
             co_await asio::this_coro::throw_if_cancelled(false);
             asio::steady_timer timer(co_await asio::this_coro::executor);
             timer.expires_after(std::chrono::seconds(10));
             auto [error] =
                 co_await timer.async_wait(asio::as_tuple(asio::use_awaitable));
             canceled = error == asio::error::operation_aborted;
             Response<Text> response;
             response.message.emplace();
             co_return response;
           }))
          .ok());
  CallOptions options;
  options.transport.deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(30);
  auto request = EncodeUnaryRequest("/test/Slow", "", options);
  ASSERT_TRUE(request.ok());
  bool done = false;
  asio::co_spawn(loop, server.Handle(std::move(*request.value())),
                 [&](auto exception, HttpMessage response) {
                   EXPECT_FALSE(exception);
                   EXPECT_TRUE(canceled);
                   EXPECT_EQ(DecodeUnaryResponse(std::move(response),
                                                 Codec::kProtobuf, 1024)
                                 .status.code,
                             Code::kDeadlineExceeded);
                   done = true;
                 });
  loop.run();
  EXPECT_TRUE(done);
}
TEST(Rpc, TypedHttp2Loopback) {
  asio::io_context loop;
  Server server;
  ASSERT_TRUE(
      (server.RegisterUnary<Text, Text>(
           "/test.Service/Echo",
           [](Request<Text> request) -> asio::awaitable<Response<Text>> {
             Response<Text> response;
             response.message = std::move(request.message);
             response.trailers = {{"cost", "1"}};
             co_return response;
           }))
          .ok());
  asio::error_code error;
  asio::ip::tcp::acceptor acceptor(loop);
  acceptor.open(asio::ip::tcp::v4(), error);
  ASSERT_FALSE(error);
  acceptor.bind({asio::ip::address_v4::loopback(), 0}, error);
  ASSERT_FALSE(error);
  acceptor.listen(1, error);
  ASSERT_FALSE(error);
  auto endpoint = acceptor.local_endpoint(error);
  ASSERT_FALSE(error);
  asio::ip::tcp::socket socket(loop);
  socket.connect(endpoint, error);
  ASSERT_FALSE(error);
  asio::ip::tcp::socket accepted(loop);
  acceptor.accept(accepted, error);
  ASSERT_FALSE(error);
  Client client([&socket](HttpMessage request, TransportOptions options)
                    -> asio::awaitable<Result<HttpMessage>> {
    request.headers.insert(request.headers.begin(),
                           {{":scheme", "http"}, {":authority", "localhost"}});
    co_return co_await UnaryHttp2(std::move(socket), std::move(request.headers),
                                  std::move(request.body), options);
  });
  asio::co_spawn(
      loop,
      ServeHttp2(
          std::move(accepted),
          [&server](HttpMessage request) -> asio::awaitable<HttpMessage> {
            co_return co_await server.Handle(std::move(request));
          }),
      [](auto exception, Status status) {
        EXPECT_FALSE(exception);
        EXPECT_TRUE(status.ok()) << status.message;
      });
  Text input;
  input.set_value("typed network RPC");
  CallOptions options;
  options.compress = true;
  options.transport.deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(3);
  bool done = false;
  asio::co_spawn(loop,
                 client.Unary<Text, Text>("/test.Service/Echo", input, options),
                 [&done](auto exception, Response<Text> response) {
                   EXPECT_FALSE(exception);
                   ASSERT_TRUE(response.status.ok()) << response.status.message;
                   ASSERT_TRUE(response.message);
                   EXPECT_EQ(response.message->value(), "typed network RPC");
                   EXPECT_EQ(response.trailers, (Metadata{{"cost", "1"}}));
                   done = true;
                 });
  loop.run();
  EXPECT_TRUE(done);
}
TEST(Rpc, RoutesStreamingWithOneHeaderReadAndSaturatesCompletionDeadline) {
  asio::io_context loop;
  Server server;
  StreamingRequest request;
  request.procedure = "/test.Service/Missing";
  auto headers = EncodeStreamingRequest(request);
  ASSERT_TRUE(headers.ok());
  auto stream = std::make_shared<test::RecordingByteStream>(
      loop.get_executor(), std::move(*headers.value()));
  StreamServerOptions options;
  options.completion_timeout = (std::chrono::milliseconds::max)();

  bool done = false;
  asio::co_spawn(loop, server.HandleHttpStream(stream, options),
                 [&](auto exception, Status status) {
                   EXPECT_FALSE(exception);
                   EXPECT_TRUE(status.ok()) << status.message;
                   done = true;
                 });
  loop.run();
  EXPECT_TRUE(done);
  EXPECT_EQ(stream->header_reads, 1u);
  EXPECT_EQ(stream->deadline, (std::chrono::steady_clock::time_point::max)());
  EXPECT_FALSE(stream->response.body.empty());
}
TEST(Rpc, RejectionAbortsWhenCompletionDeadlineCannotBeInstalled) {
  asio::io_context loop;
  Server server;
  Metadata headers{{":method", "GET"},
                   {":path", "/test.Service/Missing"},
                   {"content-type", "application/connect+proto"}};
  auto stream = std::make_shared<test::RecordingByteStream>(loop.get_executor(),
                                                            std::move(headers));
  stream->deadline_status = {Code::kUnavailable, "deadline setup failed", {}};

  bool done = false;
  asio::co_spawn(loop, server.HandleStream(stream),
                 [&](auto exception, Status status) {
                   EXPECT_FALSE(exception);
                   EXPECT_EQ(status.code, stream->deadline_status.code);
                   EXPECT_EQ(status.message, stream->deadline_status.message);
                   done = true;
                 });
  loop.run();
  EXPECT_TRUE(done);
  EXPECT_TRUE(stream->canceled);
  EXPECT_TRUE(stream->response.headers.empty());
}
}  // namespace
}  // namespace connectrpc
