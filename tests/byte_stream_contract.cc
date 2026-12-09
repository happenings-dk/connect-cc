// byte_stream_contract.cc | tests/byte_stream_contract.cc | rev 0.1.0
#include "byte_stream_contract.h"

#include <asio/bind_cancellation_slot.hpp>
#include <asio/cancellation_signal.hpp>
#include <asio/co_spawn.hpp>
#include <asio/experimental/channel.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <asio/use_awaitable.hpp>
#include <chrono>
#include <exception>
#include <optional>
#include <utility>

namespace connectrpc::test {
namespace {
using Clock = std::chrono::steady_clock;
using Notification = asio::experimental::channel<void(asio::error_code)>;
constexpr size_t kUploadBytes = 1024 * 1024;
constexpr auto kWatchdog = std::chrono::seconds(5);

template <typename T>
class Operation {
 public:
  Operation(asio::any_io_executor executor, asio::awaitable<T> operation)
      : state_(std::make_shared<State>(executor)) {
    asio::co_spawn(
        executor, std::move(operation),
        asio::bind_cancellation_slot(
            state_->cancel.slot(), [state = state_](auto error, T result) {
              EXPECT_FALSE(error);
              state->result.emplace(std::move(result));
              EXPECT_TRUE(state->joined.try_send(asio::error_code{}));
            }));
  }

  bool done() const { return state_->result.has_value(); }
  void Cancel() { state_->cancel.emit(asio::cancellation_type::terminal); }
  asio::awaitable<T> Join() {
    co_await state_->joined.async_receive(asio::use_awaitable);
    co_return std::move(*state_->result);
  }

 private:
  struct State {
    explicit State(asio::any_io_executor executor) : joined(executor, 1) {}
    asio::cancellation_signal cancel;
    Notification joined;
    std::optional<T> result;
  };
  std::shared_ptr<State> state_;
};

asio::awaitable<Result<std::string>> ReadBody(ByteStream& stream) {
  std::string body;
  for (;;) {
    auto read = co_await stream.Read();
    if (!read.ok()) co_return Result<std::string>(read.status());
    if (!*read.value()) co_return Result<std::string>(std::move(body));
    body.append(**read.value());
  }
}

asio::awaitable<void> RunCase(
    const ByteStreamAdapter& adapter, asio::io_context& loop,
    const std::function<asio::awaitable<void>(ByteStreamPair&)>& operation) {
  auto opened = co_await adapter.open(loop);
  EXPECT_TRUE(opened.ok()) << opened.status().message;
  if (!opened.ok()) co_return;
  auto& pair = *opened.value();
  EXPECT_TRUE(pair.client);
  EXPECT_TRUE(pair.server);
  EXPECT_TRUE(pair.close);
  std::exception_ptr failure;
  if (pair.client && pair.server && pair.close) {
    try {
      co_await operation(pair);
    } catch (...) {
      failure = std::current_exception();
    }
  }
  if (pair.close) co_await pair.close();
  if (failure) std::rethrow_exception(failure);
}

// Spawn on the stream's executor, then give the dispatched call a turn on
// that executor before signaling it. The test peer leaves the body open.
asio::awaitable<void> CancelServerRead(const ByteStreamPair& pair) {
  auto request = co_await pair.server->ReadHeaders();
  EXPECT_TRUE(request.ok());
  if (!request.ok()) co_return;
  auto executor = pair.server->executor();
  Operation read(executor, pair.server->Read());
  co_await asio::post(executor, asio::use_awaitable);
  EXPECT_FALSE(read.done());
  read.Cancel();
  EXPECT_EQ((co_await read.Join()).status().code, Code::kCanceled);

  HttpMessage response{0, {{":status", "200"}}, "still writable"};
  auto sent = co_await pair.server->SendResponse(std::move(response));
  EXPECT_TRUE(sent.ok()) << sent.message;
  if (!sent.ok()) co_return;
  EXPECT_TRUE((co_await pair.server->FinishSend()).ok());
  EXPECT_TRUE((co_await pair.client->ReadHeaders()).ok());
  auto body = co_await ReadBody(*pair.client);
  EXPECT_TRUE(body.ok()) << body.status().message;
  if (body.ok()) EXPECT_EQ(*body.value(), "still writable");
  EXPECT_TRUE((co_await pair.client->CloseSend({})).ok());
  EXPECT_TRUE((co_await pair.client->Finish()).ok());
  EXPECT_TRUE((co_await pair.server->DiscardRead()).ok());
}

asio::awaitable<void> CancelObserver(const ByteStreamPair& pair) {
  auto executor = pair.server->executor();
  Operation observer(executor, pair.server->WaitClosed());
  co_await asio::post(executor, asio::use_awaitable);
  EXPECT_FALSE(observer.done());
  observer.Cancel();
  EXPECT_EQ((co_await observer.Join()).code, Code::kCanceled);

  // An observer cancellation leaves request bytes and the write direction.
  EXPECT_TRUE((co_await pair.client->Write("request")).ok());
  EXPECT_TRUE((co_await pair.client->CloseSend({})).ok());
  EXPECT_TRUE((co_await pair.server->ReadHeaders()).ok());
  auto body = co_await ReadBody(*pair.server);
  EXPECT_TRUE(body.ok()) << body.status().message;
  if (body.ok()) EXPECT_EQ(*body.value(), "request");
  HttpMessage response{0, {{":status", "204"}}, ""};
  EXPECT_TRUE((co_await pair.server->SendResponse(std::move(response))).ok());
  EXPECT_TRUE((co_await pair.server->FinishSend()).ok());
  EXPECT_TRUE((co_await pair.server->WaitClosed()).ok());
  EXPECT_TRUE((co_await pair.client->ReadHeaders()).ok());
  auto eof = co_await pair.client->Read();
  EXPECT_TRUE(eof.ok() && !*eof.value());
  EXPECT_TRUE((co_await pair.client->Finish()).ok());
}

asio::awaitable<void> ReadEarlyResponse(const ByteStreamPair& pair) {
  auto executor = pair.client->executor();
  Operation upload(executor,
                   pair.client->Write(std::string(kUploadBytes, 'x')));
  EXPECT_TRUE((co_await pair.server->ReadHeaders()).ok());
  auto first = co_await pair.server->Read();
  EXPECT_TRUE(first.ok() && *first.value() && !(**first.value()).empty());
  EXPECT_FALSE(upload.done());
  EXPECT_EQ((co_await pair.server->DiscardRead()).code,
            Code::kFailedPrecondition);

  Metadata sent_trailers{{"result", "complete"}};
  HttpMessage response{0, {{":status", "403"}}, "denied"};
  auto sent =
      co_await pair.server->SendResponse(std::move(response), sent_trailers);
  EXPECT_TRUE(sent.ok()) << sent.message;
  if (sent.ok()) {
    auto flushed = co_await pair.server->FinishSend();
    EXPECT_TRUE(flushed.ok()) << flushed.message;
    if (flushed.ok()) {
      auto headers = co_await pair.client->ReadHeaders();
      EXPECT_TRUE(headers.ok());
      if (headers.ok()) {
        EXPECT_FALSE(headers.value()->empty());
        if (!headers.value()->empty())
          EXPECT_EQ(headers.value()->front(),
                    (std::pair<std::string, std::string>{":status", "403"}));
      }
      auto body = co_await ReadBody(*pair.client);
      EXPECT_TRUE(body.ok()) << body.status().message;
      if (body.ok()) EXPECT_EQ(*body.value(), "denied");
      // The trailers belong to the completed response, even while Write
      // waits for peer request credit and no request half-close was sent.
      auto received = co_await pair.client->ReadTrailers();
      EXPECT_TRUE(received.ok()) << received.status().message;
      if (received.ok()) EXPECT_EQ(*received.value(), sent_trailers);
      EXPECT_FALSE(upload.done());
    }
  }
  EXPECT_TRUE((co_await pair.client->Cancel()).ok());
  EXPECT_FALSE((co_await upload.Join()).ok());
  if (sent.ok()) EXPECT_TRUE((co_await pair.server->DiscardRead()).ok());
}

asio::awaitable<void> CancelStream(const ByteStreamPair& pair) {
  auto executor = pair.client->executor();
  Operation read(executor, pair.client->ReadHeaders());
  Operation upload(executor,
                   pair.client->Write(std::string(kUploadBytes, 'x')));
  auto first = co_await pair.server->Read();
  EXPECT_TRUE(first.ok() && *first.value() && !(**first.value()).empty());
  EXPECT_FALSE(read.done());
  EXPECT_FALSE(upload.done());
  EXPECT_TRUE((co_await pair.client->Cancel()).ok());
  EXPECT_EQ((co_await read.Join()).status().code, Code::kCanceled);
  EXPECT_EQ((co_await upload.Join()).code, Code::kCanceled);
  // An HTTP/1.1 peer can have body data queued ahead of the socket EOF.
  // Read it so the receiver can observe the interrupted request.
  EXPECT_FALSE((co_await ReadBody(*pair.server)).ok());
  EXPECT_FALSE((co_await pair.server->WaitClosed()).ok());
}

asio::awaitable<void> ExpireStream(const ByteStreamPair& pair) {
  auto executor = pair.client->executor();
  Operation read(executor, pair.client->ReadHeaders());
  co_await asio::post(executor, asio::use_awaitable);
  EXPECT_FALSE(read.done());
  EXPECT_TRUE((co_await pair.client->SetDeadline(Clock::now())).ok());
  EXPECT_EQ((co_await read.Join()).status().code, Code::kDeadlineExceeded);
  EXPECT_FALSE((co_await pair.server->WaitClosed()).ok());
}

asio::awaitable<void> ReleaseStream(ByteStreamPair& pair) {
  Operation observer(pair.server->executor(), pair.server->WaitClosed());
  co_await asio::post(pair.server->executor(), asio::use_awaitable);
  EXPECT_FALSE(observer.done());
  pair.client.reset();
  EXPECT_FALSE((co_await observer.Join()).ok());
}
}  // namespace

void ByteStreamContract::Exercise(
    std::function<asio::awaitable<void>(ByteStreamPair&)> operation) {
  asio::io_context loop;
  asio::steady_timer watchdog(loop, kWatchdog);
  watchdog.async_wait([&loop](asio::error_code error) {
    if (error) return;
    ADD_FAILURE() << "byte-stream adapter did not complete and join";
    loop.stop();
  });
  asio::co_spawn(loop, RunCase(GetParam(), loop, operation),
                 [&watchdog](auto error) {
                   EXPECT_FALSE(error);
                   watchdog.cancel();
                 });
  loop.run();
}

TEST_P(ByteStreamContract, CancelingServerReadPreservesResponse) {
  Exercise(CancelServerRead);
}

TEST_P(ByteStreamContract, CancelingObserverLeavesBothDirectionsUsable) {
  Exercise(CancelObserver);
}

TEST_P(ByteStreamContract, ReadTrailersDuringInterruptedUpload) {
  Exercise(ReadEarlyResponse);
}

TEST_P(ByteStreamContract, CancelWakesPendingReadAndUpload) {
  Exercise(CancelStream);
}

TEST_P(ByteStreamContract, DeadlineWakesPendingRead) { Exercise(ExpireStream); }

TEST_P(ByteStreamContract, DroppingLastHandleWakesPeer) {
  Exercise(ReleaseStream);
}
}  // namespace connectrpc::test
