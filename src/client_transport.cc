#include <algorithm>
#include <asio/as_tuple.hpp>
#include <asio/co_spawn.hpp>
#include <asio/experimental/channel.hpp>
#include <asio/strand.hpp>
#include <asio/this_coro.hpp>
#include <asio/use_awaitable.hpp>
#include <memory>
#include <utility>

#include "connectrpc/http2_connection.h"
#include "connectrpc/transport.h"

namespace connectrpc {
namespace {
using HttpResult = Result<HttpMessage>;
asio::awaitable<HttpResult> RunUnaryConnection(
    std::shared_ptr<Http2Connection> connection, Metadata headers,
    std::string body, TransportOptions options) {
  co_await asio::this_coro::throw_if_cancelled(false);
  auto executor = co_await asio::this_coro::executor;
  asio::experimental::channel<void(asio::error_code)> joined(executor, 1);
  asio::co_spawn(executor, connection->Run(), [&](auto exception, Status) {
    (void)exception;
    joined.try_send(asio::error_code{});
  });
  HttpResult result;
  auto stream = co_await connection->Open(std::move(headers), options.deadline);
  if (stream.ok())
    result =
        co_await UnaryByteStream(*stream.value(), std::move(body), options);
  else
    result = HttpResult(stream.status());
  co_await asio::this_coro::reset_cancellation_state(
      asio::disable_cancellation());
  if (result.ok())
    co_await connection->Shutdown(
        std::min(options.deadline,
                 std::chrono::steady_clock::now() + std::chrono::seconds(1)));
  else
    co_await connection->Cancel();
  co_await joined.async_receive(asio::as_tuple(asio::use_awaitable));
  co_return result;
}
asio::awaitable<HttpResult> DispatchConnection(
    Result<std::shared_ptr<Http2Connection>> connection, Metadata headers,
    std::string body, TransportOptions options) {
  co_await asio::this_coro::throw_if_cancelled(false);
  if (!connection.ok()) co_return HttpResult(connection.status());
  if ((co_await asio::this_coro::cancellation_state).cancelled() !=
      asio::cancellation_type::none) {
    co_await asio::this_coro::reset_cancellation_state(
        asio::disable_cancellation());
    co_await (*connection.value())->Cancel();
    co_return HttpResult(Status{Code::kCanceled, "call canceled", {}});
  }
  auto [exception, result] = co_await asio::co_spawn(
      asio::make_strand(co_await asio::this_coro::executor),
      RunUnaryConnection(*connection.value(), std::move(headers),
                         std::move(body), options),
      asio::as_tuple(asio::use_awaitable));
  if (exception)
    co_return HttpResult({Code::kInternal, "unary connection failed", {}});
  co_return result;
}
}  // namespace
asio::awaitable<Result<HttpMessage>> UnaryHttp2(asio::ip::tcp::socket socket,
                                                Metadata headers,
                                                std::string body,
                                                TransportOptions options) {
  Http2StreamOptions limits;
  limits.max_metadata_bytes = options.max_metadata_bytes;
  return DispatchConnection(
      Http2Connection::Create(std::move(socket), Http2Session::Role::kClient,
                              limits),
      std::move(headers), std::move(body), options);
}
asio::awaitable<Result<HttpMessage>> UnaryHttp2Tls(
    asio::ssl::stream<asio::ip::tcp::socket> stream, std::string hostname,
    Metadata headers, std::string body, TransportOptions options) {
  Http2StreamOptions limits;
  limits.max_metadata_bytes = options.max_metadata_bytes;
  return DispatchConnection(
      Http2Connection::CreateTls(std::move(stream), Http2Session::Role::kClient,
                                 std::move(hostname), limits, options.deadline),
      std::move(headers), std::move(body), options);
}
}  // namespace connectrpc
