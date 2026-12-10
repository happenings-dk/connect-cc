// byte_stream.cc | src/byte_stream.cc | rev 0.1.0
#include "connectrpc/byte_stream.h"

#include <asio/as_tuple.hpp>
#include <asio/co_spawn.hpp>
#include <asio/experimental/channel.hpp>
#include <asio/strand.hpp>
#include <asio/this_coro.hpp>
#include <asio/use_awaitable.hpp>
#include <memory>
#include <utility>

namespace connectrpc {
namespace {
using HttpResult = Result<HttpMessage>;
struct ExchangeState {
  explicit ExchangeState(asio::any_io_executor executor)
      : joined(executor, 1) {}
  asio::experimental::channel<void(asio::error_code)> joined;
  Status written;
  bool cancel_started = false;
};
Status Canceled() { return {Code::kCanceled, "call canceled", {}}; }
asio::awaitable<void> CancelStream(const std::shared_ptr<ByteStream>& stream) {
  try {
    co_await stream->Cancel();
  } catch (...) {
    // Preserve the original exchange outcome through adapter cleanup.
  }
}
asio::awaitable<Status> WriteBody(std::shared_ptr<ByteStream> stream,
                                  std::string body, ExchangeState& state) {
  co_await asio::this_coro::throw_if_cancelled(false);
  Status status;
  try {
    status = co_await stream->Write(std::move(body));
    if (status.ok()) status = co_await stream->CloseSend({});
  } catch (...) {
    status = {Code::kInternal, "writer failed", {}};
  }
  // NO_ERROR may stop an upload after a complete response. Keep that response
  // readable; all other write failures wake the reader by aborting the stream.
  if (!status.ok() && status.code != Code::kFailedPrecondition &&
      !std::exchange(state.cancel_started, true))
    co_await CancelStream(stream);
  co_return status;
}
asio::awaitable<HttpResult> ReadBody(std::shared_ptr<ByteStream> stream,
                                     TransportOptions options) {
  auto headers = co_await stream->ReadHeaders();
  if (!headers.ok()) co_return HttpResult(headers.status());
  size_t remaining = options.max_metadata_bytes;
  for (const auto& [name, value] : *headers.value()) {
    if (remaining < 32 || name.size() > remaining - 32 ||
        value.size() > remaining - 32 - name.size())
      co_return HttpResult(
          {Code::kResourceExhausted, "response metadata exceeds limit", {}});
    remaining -= 32 + name.size() + value.size();
  }
  HttpMessage response;
  response.headers = std::move(*headers.value());
  for (;;) {
    auto bytes = co_await stream->Read();
    if (!bytes.ok()) co_return HttpResult(bytes.status());
    if (!*bytes.value()) break;
    if ((**bytes.value()).size() >
        options.max_body_bytes - response.body.size())
      co_return HttpResult(
          {Code::kResourceExhausted, "response exceeds limit", {}});
    response.body.append(**bytes.value());
  }
  co_return HttpResult(std::move(response));
}
// Runs on one strand. No writer survives the operation, including cancellation
// and a server response received before the upload completes.
asio::awaitable<HttpResult> ExchangeBody(std::shared_ptr<ByteStream> stream,
                                         std::string body,
                                         TransportOptions options) {
  co_await asio::this_coro::throw_if_cancelled(false);
  auto executor = co_await asio::this_coro::executor;
  Status rejected;
  if ((co_await asio::this_coro::cancellation_state).cancelled() !=
      asio::cancellation_type::none)
    rejected = Canceled();
  else if (options.deadline <= std::chrono::steady_clock::now())
    rejected = {Code::kDeadlineExceeded, "deadline exceeded", {}};
  else if (body.size() > options.max_body_bytes)
    rejected = {Code::kResourceExhausted, "request exceeds limit", {}};
  if (rejected.ok()) {
    try {
      rejected = co_await stream->SetDeadline(options.deadline);
    } catch (...) {
      rejected = {Code::kInternal, "deadline setup failed", {}};
    }
  }
  if (!rejected.ok()) {
    co_await asio::this_coro::reset_cancellation_state(
        asio::disable_cancellation());
    co_await CancelStream(stream);
    co_return HttpResult(rejected);
  }
  auto state = std::make_shared<ExchangeState>(executor);
  asio::co_spawn(executor, WriteBody(stream, std::move(body), *state),
                 [state](auto exception, Status written) {
                   state->written =
                       exception ? Status{Code::kInternal, "writer failed", {}}
                                 : std::move(written);
                   state->joined.try_send(asio::error_code{});
                 });
  HttpResult response;
  try {
    response = co_await ReadBody(stream, options);
  } catch (...) {
    response = HttpResult({Code::kInternal, "reader failed", {}});
  }
  bool canceled = (co_await asio::this_coro::cancellation_state).cancelled() !=
                  asio::cancellation_type::none;
  co_await asio::this_coro::reset_cancellation_state(
      asio::disable_cancellation());
  // Connect unary uses prefixed headers for trailers. EOF is authoritative;
  // do not wait for an unfinished request before preserving its response.
  if (!std::exchange(state->cancel_started, true))
    co_await CancelStream(stream);
  co_await state->joined.async_receive(asio::as_tuple(asio::use_awaitable));
  if (canceled) co_return HttpResult(Canceled());
  if (!response.ok() && response.status().code == Code::kCanceled &&
      !state->written.ok())
    co_return HttpResult(state->written);
  co_return response;
}
}  // namespace
asio::awaitable<Result<HttpMessage>> UnaryByteStream(
    std::shared_ptr<ByteStream> stream, std::string body,
    TransportOptions options) {
  co_await asio::this_coro::throw_if_cancelled(false);
  if (!stream)
    co_return HttpResult({Code::kInvalidArgument, "missing byte stream", {}});
  if ((co_await asio::this_coro::cancellation_state).cancelled() !=
      asio::cancellation_type::none) {
    co_await asio::this_coro::reset_cancellation_state(
        asio::disable_cancellation());
    co_await CancelStream(stream);
    co_return HttpResult(Canceled());
  }
  auto executor = asio::make_strand(stream->executor());
  auto [exception, result] = co_await asio::co_spawn(
      executor, ExchangeBody(std::move(stream), std::move(body), options),
      asio::as_tuple(asio::use_awaitable));
  if (exception)
    co_return HttpResult({Code::kInternal, "unary exchange failed", {}});
  co_return result;
}
}  // namespace connectrpc
