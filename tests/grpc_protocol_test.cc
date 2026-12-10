#include "connectrpc/grpc_protocol.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <string_view>
#include <vector>

#include "connectrpc/envelope.h"
#include "connectrpc/grpc_web_protocol.h"
#include "connectrpc/http2_stream.h"
#include "gtest/gtest.h"

namespace connectrpc {
namespace {
TEST(GrpcProtocol, TimeoutUnitsBoundsAndInvalidInput) {
  using Clock = std::chrono::steady_clock;
  for (const auto& [text, duration] :
       std::vector<std::pair<std::string, std::chrono::nanoseconds>>{
           {"1n", std::chrono::nanoseconds(1)},
           {"1u", std::chrono::microseconds(1)},
           {"1m", std::chrono::milliseconds(1)},
           {"1S", std::chrono::seconds(1)},
           {"1M", std::chrono::minutes(1)},
           {"1H", std::chrono::hours(1)}}) {
    auto before = Clock::now();
    auto parsed = DecodeGrpcTimeout(text);
    ASSERT_TRUE(parsed.ok());
    EXPECT_GE(*parsed.value(), before + duration);
    EXPECT_LE(*parsed.value(), Clock::now() + duration);
  }
  EXPECT_EQ(*DecodeGrpcTimeout("").value(), Clock::time_point::max());
  EXPECT_EQ(*DecodeGrpcTimeout("99999999H").value(), Clock::time_point::max());
  auto immediate = DecodeGrpcTimeout("0m");
  ASSERT_TRUE(immediate.ok());
  EXPECT_LE(*immediate.value(), Clock::now());
  for (std::string_view invalid :
       {"1", "1s", "-1S", "+1S", "100000000n", "1.5S", "m", "1 S"})
    EXPECT_FALSE(DecodeGrpcTimeout(invalid).ok()) << invalid;
  for (auto duration : {std::chrono::seconds(1), std::chrono::seconds(100),
                        std::chrono::seconds(100000)}) {
    auto deadline = Clock::now() + duration;
    auto encoded = EncodeGrpcTimeout(deadline);
    ASSERT_TRUE(encoded.ok());
    EXPECT_LE(encoded.value()->size(), 9);
    auto decoded = DecodeGrpcTimeout(*encoded.value());
    ASSERT_TRUE(decoded.ok());
    EXPECT_GE(*decoded.value(), deadline);
    EXPECT_LT(*decoded.value(), deadline + std::chrono::seconds(1));
  }
  EXPECT_EQ(EncodeGrpcTimeout(Clock::now()).status().code,
            Code::kDeadlineExceeded);
}
TEST(GrpcProtocol, HeadersCodecsAndMetadata) {
  for (Codec codec : {Codec::kProtobuf, Codec::kJson}) {
    StreamingRequest request;
    request.protocol = Protocol::kGrpc;
    request.procedure = "/example.Service/Call";
    request.codec = codec;
    request.gzip = true;
    request.headers = {{"trace-bin", "AQI"}, {"custom", "a"}, {"custom", "b"}};
    auto encoded = EncodeStreamingRequest(request);
    ASSERT_TRUE(encoded.ok());
    auto decoded = DecodeStreamingRequest(*encoded.value());
    ASSERT_TRUE(decoded.ok()) << decoded.status().message;
    EXPECT_EQ(decoded.value()->protocol, Protocol::kGrpc);
    EXPECT_EQ(decoded.value()->codec, codec);
    EXPECT_EQ(decoded.value()->headers, request.headers);
    EXPECT_TRUE(decoded.value()->gzip);
    EXPECT_TRUE(decoded.value()->accept_gzip);
    auto response =
        EncodeGrpcResponse({codec, request.headers, true, Protocol::kGrpc});
    ASSERT_TRUE(response.ok());
    auto parsed = DecodeGrpcResponse(*response.value(), codec, true);
    ASSERT_TRUE(parsed.ok());
    EXPECT_EQ(parsed.value()->headers, request.headers);
    EXPECT_FALSE(DecodeGrpcResponse(*response.value(), codec, false).ok());
    encoded.value()->emplace_back("grpc-encoding", "gzip");
    EXPECT_FALSE(DecodeGrpcRequest(*encoded.value()).ok());
  }
  EXPECT_EQ(*ParseGrpcContentType("application/grpc").value(),
            Codec::kProtobuf);
  EXPECT_FALSE(ParseGrpcContentType("application/grpc-web+proto").ok());
  EXPECT_FALSE(
      ParseGrpcContentType("application/grpc+json; charset=latin1").ok());
  EXPECT_TRUE(
      ParseGrpcContentType("application/grpc+json; charset=utf-8").ok());
  StreamingRequest reserved;
  reserved.procedure = "/example.Service/Call";
  reserved.headers = {{"grpc-status", "0"}};
  EXPECT_FALSE(EncodeGrpcRequest(reserved).ok());
}
TEST(GrpcProtocol, BareMediaTypeParametersAndEmptyTimeout) {
  const Metadata headers{{":method", "POST"},
                         {":path", "/example.Service/Call"},
                         {"content-type", "Application/GRPC; ext=value"}};
  auto request = DecodeStreamingRequest(headers);
  ASSERT_TRUE(request.ok()) << request.status().message;
  EXPECT_EQ(request.value()->protocol, Protocol::kGrpc);
  EXPECT_EQ(request.value()->codec, Codec::kProtobuf);
  auto response = DecodeGrpcResponse(
      {{":status", "200"}, {"content-type", headers.back().second}},
      Codec::kProtobuf, false);
  ASSERT_TRUE(response.ok()) << response.status().message;
  Metadata bad_timeout = headers;
  bad_timeout.emplace_back("grpc-timeout", "");
  EXPECT_EQ(DecodeStreamingRequest(bad_timeout).status().code,
            Code::kInvalidArgument);
}
TEST(GrpcProtocol, ApplicationBudgetChargesEncodedValuesSeparatelyFromWire) {
  const Metadata custom{{"data-bin", "AQI="}};
  constexpr size_t kEncodedFieldSize = 32 + 8 + 4;
  constexpr auto kApplicationLimit = "gRPC application metadata exceeds limit";
  for (Protocol protocol : {Protocol::kGrpc, Protocol::kGrpcWeb}) {
    StreamingRequest request;
    request.procedure = "/example.Service/Call";
    request.protocol = protocol;
    request.headers = custom;
    const StreamingResponse response{Codec::kProtobuf, custom, false, protocol};
    auto decode_response = [&](const Metadata& headers,
                               const StreamLimits& limits) {
      return protocol == Protocol::kGrpc
                 ? DecodeGrpcResponse(headers, response.codec, false, limits)
                 : DecodeGrpcWebResponse(headers, response.codec, false,
                                         limits);
    };

    StreamLimits limits;
    limits.max_application_metadata_bytes = kEncodedFieldSize;
    auto wire_request = EncodeStreamingRequest(request, limits);
    auto wire_response = EncodeStreamingResponse(response, limits);
    ASSERT_TRUE(wire_request.ok());
    ASSERT_TRUE(wire_response.ok());
    auto decoded_request =
        DecodeStreamingRequest(*wire_request.value(), limits);
    auto decoded_response = decode_response(*wire_response.value(), limits);
    ASSERT_TRUE(decoded_request.ok());
    ASSERT_TRUE(decoded_response.ok());
    EXPECT_EQ(decoded_request.value()->headers, custom);
    EXPECT_EQ(decoded_response.value()->headers, custom);

    // Protocol fields count at the transport despite fitting the RPC budget.
    Http2StreamOptions transport;
    transport.max_metadata_bytes = kEncodedFieldSize;
    Http2StreamEvents events;
    events.headers = [](int32_t, Metadata, bool, bool) {};
    events.data = [](int32_t, std::string_view) {};
    events.end = [](int32_t) {};
    events.close = [](int32_t, Status) {};
    auto session = Http2StreamSession::Create(Http2Session::Role::kClient,
                                              transport, std::move(events));
    ASSERT_TRUE(session.ok());
    auto open =
        (*session.value())->StartRequest(std::move(*wire_request.value()));
    EXPECT_EQ(open.status().code, Code::kResourceExhausted);
    EXPECT_EQ(open.status().message, "HTTP/2 wire metadata exceeds limit");

    limits.max_application_metadata_bytes = kEncodedFieldSize - 1;
    EXPECT_EQ(EncodeStreamingRequest(request, limits).status().message,
              kApplicationLimit);
    EXPECT_EQ(EncodeStreamingResponse(response, limits).status().message,
              kApplicationLimit);
    EXPECT_EQ(decode_response(*wire_response.value(), limits).status().message,
              kApplicationLimit);
    request.headers.front().second = "?";
    limits.max_application_metadata_bytes = 0;
    EXPECT_EQ(EncodeStreamingRequest(request, limits).status().code,
              Code::kInvalidArgument);
  }
}
TEST(GrpcProtocol, ApplicationRequestBudgetExcludesProtocolHeaders) {
  const Metadata user_agent{{"user-agent", "grpc-go-connect/1.21.1"}};
  for (Protocol protocol : {Protocol::kGrpc, Protocol::kGrpcWeb}) {
    StreamingRequest request;
    request.procedure = "/example.Service/Call";
    request.protocol = protocol;
    request.headers = user_agent;
    StreamLimits limits;
    limits.max_application_metadata_bytes = 0;
    if (protocol == Protocol::kGrpcWeb) {
      request.headers.emplace_back("x-user-agent", user_agent.front().second);
      request.headers.emplace_back("x-grpc-web", "1");
      EXPECT_EQ(EncodeGrpcRequest(request, limits).status().code,
                Code::kResourceExhausted);
    }
    auto wire = EncodeStreamingRequest(request, limits);
    ASSERT_TRUE(wire.ok()) << wire.status().message;
    ASSERT_GE(wire.value()->size(), request.headers.size());
    for (const auto& header : request.headers)
      EXPECT_NE(std::find(wire.value()->begin(), wire.value()->end(), header),
                wire.value()->end());
    auto received = DecodeStreamingRequest(*wire.value(), limits);
    ASSERT_TRUE(received.ok()) << received.status().message;
    EXPECT_EQ(received.value()->headers, user_agent);

    wire.value()->emplace_back("custom", "value");
    auto rejected = DecodeStreamingRequest(*wire.value(), limits);
    EXPECT_EQ(rejected.status().code, Code::kResourceExhausted);
    EXPECT_EQ(rejected.status().message,
              "gRPC application metadata exceeds limit");
  }
}
TEST(GrpcProtocol, JoinedBinaryTrailersChargeEachApplicationField) {
  const Metadata incoming{{"grpc-status", "0"}, {"data-bin", "AQI=, AwQ"}};
  const Metadata custom{{"data-bin", "AQI="}, {"data-bin", "AwQ"}};
  const std::string_view text_trailers =
      "grpc-status: 0\r\ndata-bin: AQI=, AwQ\r\n";
  constexpr size_t kApplicationSize = (32 + 8 + 4) + (32 + 8 + 3);
  StreamLimits limits;
  limits.max_application_metadata_bytes = kApplicationSize;
  auto decoded = DecodeGrpcTrailers(incoming, limits);
  ASSERT_TRUE(decoded.ok());
  EXPECT_EQ(decoded.value()->trailers, custom);
  auto encoded = EncodeGrpcTrailers({{}, custom}, limits);
  ASSERT_TRUE(encoded.ok());
  auto web_decoded = DecodeGrpcWebTrailers(text_trailers, limits);
  ASSERT_TRUE(web_decoded.ok());
  EXPECT_EQ(web_decoded.value()->trailers, custom);
  EXPECT_TRUE(EncodeGrpcWebTrailers({{}, custom}, limits).ok());

  limits.max_application_metadata_bytes = kApplicationSize - 1;
  EXPECT_EQ(DecodeGrpcTrailers(incoming, limits).status().message,
            "gRPC application metadata exceeds limit");
  EXPECT_EQ(EncodeGrpcTrailers({{}, custom}, limits).status().message,
            "gRPC application metadata exceeds limit");
  EXPECT_EQ(DecodeGrpcWebTrailers(text_trailers, limits).status().message,
            "gRPC application metadata exceeds limit");
  EXPECT_EQ(EncodeGrpcWebTrailers({{}, custom}, limits).status().message,
            "gRPC application metadata exceeds limit");

  limits.max_application_metadata_bytes = kApplicationSize;
  limits.max_metadata_bytes = kApplicationSize;
  EXPECT_EQ(DecodeGrpcTrailers(incoming, limits).status().message,
            "gRPC terminal header block exceeds limit");
  EXPECT_EQ(EncodeGrpcTrailers({{}, custom}, limits).status().message,
            "gRPC terminal header block exceeds limit");

  StreamCompletion failure;
  failure.status = {
      Code::kPermissionDenied, "denied", {{"example.Detail", "error data"}}};
  limits.max_application_metadata_bytes = 0;
  limits.max_metadata_bytes = 1024;
  auto details = EncodeGrpcTrailers(failure, limits);
  ASSERT_TRUE(details.ok());
  auto status = DecodeGrpcTrailers(*details.value(), limits);
  ASSERT_TRUE(status.ok());
  EXPECT_EQ(status.value()->status.code, failure.status.code);
  ASSERT_EQ(status.value()->status.details.size(), 1);
  EXPECT_EQ(status.value()->status.details.front().value, "error data");
}
TEST(GrpcProtocol, StatusDetailsPercentEncodingAndBinaryMetadata) {
  StreamCompletion completion;
  completion.status = {Code::kPermissionDenied,
                       "no % access\n\xE2\x98\x83",
                       {{"example.Detail", std::string("\0\1", 2)}}};
  completion.trailers = {{"cost", "1"}, {"cost", "2"}, {"data-bin", "AQI="}};
  auto encoded = EncodeGrpcTrailers(completion);
  ASSERT_TRUE(encoded.ok());
  EXPECT_EQ((*encoded.value())[1].second, "no %25 access%0A%E2%98%83");
  auto decoded = DecodeGrpcTrailers(*encoded.value());
  ASSERT_TRUE(decoded.ok()) << decoded.status().message;
  EXPECT_EQ(decoded.value()->status.code, completion.status.code);
  EXPECT_EQ(decoded.value()->status.message, completion.status.message);
  ASSERT_EQ(decoded.value()->status.details.size(), 1);
  EXPECT_EQ(decoded.value()->status.details.front().type, "example.Detail");
  EXPECT_EQ(decoded.value()->status.details.front().value,
            std::string("\0\1", 2));
  EXPECT_EQ(decoded.value()->trailers, completion.trailers);
  auto tolerant = DecodeGrpcTrailers({{"grpc-status", "13"},
                                      {"grpc-message", "%x%20end%"},
                                      {"data-bin", "AQI=, AwQ"}});
  ASSERT_TRUE(tolerant.ok());
  EXPECT_EQ(tolerant.value()->status.message, "%x end%");
  EXPECT_EQ(tolerant.value()->trailers,
            (Metadata{{"data-bin", "AQI="}, {"data-bin", "AwQ"}}));
  (*encoded.value())[0].second = "3";
  EXPECT_EQ(DecodeGrpcTrailers(*encoded.value()).status().code,
            Code::kInternal);
  EXPECT_FALSE(DecodeGrpcTrailers(
                   {{"grpc-status", "3"}, {"grpc-status-details-bin", "%%%"}})
                   .ok());
  StreamLimits limits;
  limits.max_metadata_bytes = 10;
  EXPECT_EQ(EncodeGrpcTrailers(completion, limits).status().code,
            Code::kResourceExhausted);
  EXPECT_EQ(DecodeGrpcTrailers(*encoded.value(), limits).status().code,
            Code::kResourceExhausted);
}
TEST(GrpcProtocol, MissingMalformedAndDuplicateStatusCannotSucceed) {
  for (const auto& headers :
       std::vector<Metadata>{{},
                             {{"grpc-status", ""}},
                             {{"grpc-status", "oops"}},
                             {{"grpc-status", "17"}},
                             {{"grpc-status", "-1"}},
                             {{"grpc-status", "-0"}},
                             {{"grpc-status", "00"}},
                             {{"grpc-status", "0"}, {"grpc-status", "0"}}})
    EXPECT_FALSE(DecodeGrpcTrailers(headers).ok());
  EXPECT_TRUE(DecodeGrpcTrailers({{"grpc-status", "0"}}).value()->status.ok());
  EXPECT_EQ(GrpcCodeFromHttpStatus(400), Code::kInternal);
  EXPECT_EQ(GrpcCodeFromHttpStatus(401), Code::kUnauthenticated);
  EXPECT_EQ(GrpcCodeFromHttpStatus(403), Code::kPermissionDenied);
  EXPECT_EQ(GrpcCodeFromHttpStatus(404), Code::kUnimplemented);
  for (int status : {429, 502, 503, 504})
    EXPECT_EQ(GrpcCodeFromHttpStatus(status), Code::kUnavailable);
  for (int status : {200, 418, 500})
    EXPECT_EQ(GrpcCodeFromHttpStatus(status), Code::kUnknown);
}
TEST(GrpcProtocol, FragmentedMessagesAndCompressionWithoutConnectTerminal) {
  auto frame = EncodeStreamingMessage(std::string(1000, 'x'), true);
  ASSERT_TRUE(frame.ok());
  for (size_t split = 0; split <= frame.value()->size(); ++split) {
    StreamingDecoder decoder(true, true, {}, Protocol::kGrpc);
    std::vector<std::string> messages;
    for (std::string_view part :
         {std::string_view(*frame.value()).substr(0, split),
          std::string_view(*frame.value()).substr(split)}) {
      while (!part.empty()) {
        auto value = decoder.ReadOne(part);
        ASSERT_TRUE(value.ok());
        if (*value.value()) messages.push_back(std::move(**value.value()));
      }
    }
    EXPECT_EQ(messages, (std::vector<std::string>{std::string(1000, 'x')}));
    EXPECT_TRUE(
        decoder.Finish().ok());  // gRPC status is separately in HTTP trailers.
  }
  auto terminal = EncodeEndStream({});
  std::string_view bytes = *terminal.value();
  StreamingDecoder decoder(true, false, {}, Protocol::kGrpc);
  EXPECT_FALSE(decoder.ReadOne(bytes).ok());
}
}  // namespace
}  // namespace connectrpc
