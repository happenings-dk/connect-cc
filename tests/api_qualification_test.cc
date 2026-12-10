// api_qualification_test.cc | tests/api_qualification_test.cc | rev 0.1.0
#include <cstddef>
#include <initializer_list>
#include <type_traits>

#include "connectrpc/grpc_protocol.h"
#include "connectrpc/grpc_web_protocol.h"
#include "connectrpc/rpc.h"
#include "gtest/gtest.h"

namespace connectrpc {
namespace {
using RequestEncoder = Result<Metadata> (*)(const StreamingRequest&,
                                            const StreamLimits&);
using RequestDecoder = Result<StreamingRequest> (*)(const Metadata&,
                                                    const StreamLimits&);
using ResponseEncoder = Result<Metadata> (*)(const StreamingResponse&,
                                             const StreamLimits&);
using ResponseDecoder = Result<StreamingResponse> (*)(const Metadata&, Codec,
                                                      bool,
                                                      const StreamLimits&);

static_assert(
    std::is_same_v<decltype(&EncodeStreamingRequest), RequestEncoder>);
static_assert(
    std::is_same_v<decltype(&DecodeStreamingRequest), RequestDecoder>);
static_assert(
    std::is_same_v<decltype(&EncodeStreamingResponse), ResponseEncoder>);
static_assert(std::is_same_v<decltype(&EncodeGrpcRequest), RequestEncoder>);
static_assert(std::is_same_v<decltype(&DecodeGrpcRequest), RequestDecoder>);
static_assert(std::is_same_v<decltype(&EncodeGrpcResponse), ResponseEncoder>);
static_assert(std::is_same_v<decltype(&DecodeGrpcResponse), ResponseDecoder>);
static_assert(std::is_same_v<decltype(&EncodeGrpcWebRequest), RequestEncoder>);
static_assert(std::is_same_v<decltype(&DecodeGrpcWebRequest), RequestDecoder>);
static_assert(
    std::is_same_v<decltype(&EncodeGrpcWebResponse), ResponseEncoder>);
static_assert(
    std::is_same_v<decltype(&DecodeGrpcWebResponse), ResponseDecoder>);

TEST(ApiQualification, MetadataOptionsPreserveDefaultBudgets) {
  constexpr size_t kDefaultMetadataBytes = 16 * 1024;
  const CallOptions unary;
  const StreamCallOptions stream;
  const StreamServerOptions server;
  EXPECT_EQ(unary.transport.max_metadata_bytes, kDefaultMetadataBytes);
  EXPECT_FALSE(unary.max_application_metadata_bytes.has_value());
  EXPECT_FALSE(stream.max_wire_metadata_bytes.has_value());
  for (const auto* limits : {&stream.limits, &stream.send_limits,
                             &server.limits, &server.send_limits}) {
    EXPECT_EQ(limits->max_metadata_bytes, kDefaultMetadataBytes);
    EXPECT_FALSE(limits->max_application_metadata_bytes.has_value());
  }
}

TEST(ApiQualification, DefaultHelperCallsAndExplicitLimits) {
  const Metadata custom{{"request-id", "qualification"}};
  StreamingRequest request;
  request.procedure = "/qualification.Service/Call";
  request.protocol = Protocol::kGrpc;
  request.headers = custom;
  StreamingResponse response;
  response.protocol = Protocol::kGrpc;
  response.headers = custom;

  // Direct calls use the new default arguments. Calls through pointers pass
  // the limits explicitly, including when they want the defaults.
  auto grpc_request = EncodeGrpcRequest(request);
  auto web_request = EncodeGrpcWebRequest(request);
  auto grpc_response = EncodeGrpcResponse(response);
  auto web_response = EncodeGrpcWebResponse(response);
  ASSERT_TRUE(grpc_request.ok()) << grpc_request.status().message;
  ASSERT_TRUE(web_request.ok()) << web_request.status().message;
  ASSERT_TRUE(grpc_response.ok()) << grpc_response.status().message;
  ASSERT_TRUE(web_response.ok()) << web_response.status().message;
  EXPECT_TRUE(DecodeGrpcRequest(*grpc_request.value()).ok());
  EXPECT_TRUE(DecodeGrpcWebRequest(*web_request.value()).ok());
  EXPECT_TRUE(
      DecodeGrpcResponse(*grpc_response.value(), response.codec, false).ok());
  EXPECT_TRUE(
      DecodeGrpcWebResponse(*web_response.value(), response.codec, false).ok());
  auto streaming_request = EncodeStreamingRequest(request);
  auto streaming_response = EncodeStreamingResponse(response);
  ASSERT_TRUE(streaming_request.ok());
  ASSERT_TRUE(streaming_response.ok());
  EXPECT_EQ(*streaming_request.value(), *grpc_request.value());
  EXPECT_EQ(*streaming_response.value(), *grpc_response.value());
  EXPECT_TRUE(DecodeStreamingRequest(*streaming_request.value()).ok());

  const RequestEncoder encode_request = &EncodeGrpcRequest;
  const RequestDecoder decode_request = &DecodeGrpcRequest;
  const ResponseEncoder encode_response = &EncodeGrpcWebResponse;
  const ResponseDecoder decode_response = &DecodeGrpcWebResponse;
  const auto default_request = encode_request(request, {});
  const auto default_response = encode_response(response, {});
  ASSERT_TRUE(default_request.ok());
  ASSERT_TRUE(default_response.ok());
  EXPECT_EQ(*default_request.value(), *grpc_request.value());
  EXPECT_EQ(*default_response.value(), *web_response.value());
  EXPECT_TRUE(decode_request(*default_request.value(), {}).ok());
  EXPECT_TRUE(
      decode_response(*default_response.value(), response.codec, false, {})
          .ok());

  StreamLimits limits;
  limits.max_application_metadata_bytes = 0;
  EXPECT_EQ(encode_request(request, limits).status().code,
            Code::kResourceExhausted);
  EXPECT_EQ(decode_request(*grpc_request.value(), limits).status().code,
            Code::kResourceExhausted);
  EXPECT_EQ(encode_response(response, limits).status().code,
            Code::kResourceExhausted);
  auto rejected_response =
      decode_response(*web_response.value(), response.codec, false, limits);
  EXPECT_EQ(rejected_response.status().code, Code::kResourceExhausted);
}
}  // namespace
}  // namespace connectrpc
