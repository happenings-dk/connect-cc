// edition_2026_test.cc | tests/edition_2026_test.cc | rev 0.1.0
#include <algorithm>
#include <array>
#include <asio/co_spawn.hpp>
#include <asio/io_context.hpp>
#include <cstddef>
#include <utility>

#include "gtest/gtest.h"
#include "test/v2026/service.connect.h"

namespace connectrpc {
namespace {
namespace bindings = ::connectrpc::generated::test::v2026;
using Local = ::connectcpp_fixture::local::Local;
using Imported = ::connectcpp_fixture::payload::Imported;

class EditionHandler final : public bindings::EditionHandler {
 public:
  asio::awaitable<Response<Imported>> Exchange(
      Request<Local> request) override {
    Response<Imported> response;
    response.message.emplace();
    response.message->set_value(request.message.value());
    co_return response;
  }
};

TEST(ApiQualification, Edition2026GeneratedUnaryRoundTrip) {
  asio::io_context loop;
  Server server;
  EditionHandler handler;
  ASSERT_TRUE(bindings::RegisterEditionHandler(server, handler).ok());
  bindings::EditionClient client{
      Client([&](HttpMessage request,
                 TransportOptions) -> asio::awaitable<Result<HttpMessage>> {
        for (const auto& header :
             Metadata{{":path", "/test.v2026.Edition/Exchange"},
                      {"connect-protocol-version", "1"}}) {
          EXPECT_NE(
              std::find(request.headers.begin(), request.headers.end(), header),
              request.headers.end());
        }
        co_return Result<HttpMessage>(
            co_await server.Handle(std::move(request)));
      })};
  Local request;
  request.set_value("Edition 2026");
#ifdef CONNECTCPP_PROTOBUF_LITE
  constexpr std::array codecs{Codec::kProtobuf};
#else
  constexpr std::array codecs{Codec::kProtobuf, Codec::kJson};
#endif
  std::size_t completed = 0;
  for (Codec codec : codecs) {
    CallOptions options;
    options.codec = codec;
    asio::co_spawn(loop, client.Exchange(request, options),
                   [&](auto exception, Response<Imported> response) {
                     EXPECT_FALSE(exception);
                     EXPECT_TRUE(response.status.ok())
                         << response.status.message;
                     if (response.message) {
                       EXPECT_EQ(response.message->value(), request.value());
                       ++completed;
                     }
                   });
  }
  loop.run();
  EXPECT_EQ(completed, codecs.size());
}
}  // namespace
}  // namespace connectrpc
