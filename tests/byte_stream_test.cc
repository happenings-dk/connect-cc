// byte_stream_test.cc | tests/byte_stream_test.cc | rev 0.1.0
#include <array>
#include <asio/bind_cancellation_slot.hpp>
#include <asio/cancellation_signal.hpp>
#include <asio/co_spawn.hpp>
#include <asio/experimental/awaitable_operators.hpp>
#include <asio/experimental/channel.hpp>
#include <asio/io_context.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <asio/strand.hpp>
#include <asio/thread_pool.hpp>
#include <asio/use_awaitable.hpp>
#include <atomic>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "byte_stream_contract.h"
#include "connectrpc/http_connection.h"
#include "recording_byte_stream.h"

namespace connectrpc::test {
namespace {
using Clock = std::chrono::steady_clock;
using Role = HttpConnection::Role;
using Tcp = asio::ip::tcp;
using TlsSocket = asio::ssl::stream<Tcp::socket>;
using Notification = asio::experimental::channel<void(asio::error_code)>;
using Opened = Result<ByteStreamPair>;
using Connected = Result<std::shared_ptr<HttpConnection>>;

struct Loopback {
  explicit Loopback(asio::io_context& loop) : joined(loop, 2) {}
  asio::ssl::context client_tls{asio::ssl::context::tls_client};
  asio::ssl::context server_tls{asio::ssl::context::tls_server};
  std::shared_ptr<HttpConnection> client;
  std::shared_ptr<HttpConnection> server;
  Notification joined;
};

asio::awaitable<void> Stop(std::shared_ptr<Loopback> pair) {
  EXPECT_TRUE((co_await pair->client->Cancel()).ok());
  EXPECT_TRUE((co_await pair->server->Cancel()).ok());
  for (int i = 0; i < 2; ++i)
    co_await pair->joined.async_receive(asio::use_awaitable);
}

asio::awaitable<Opened> OpenLoopback(asio::io_context& loop,
                                     HttpVersion version, bool tls) {
  Tcp::acceptor acceptor(loop, {asio::ip::address_v4::loopback(), 0});
  Tcp::socket client(loop);
  Tcp::socket server(loop);
  client.connect(acceptor.local_endpoint());
  acceptor.accept(server);
  client.set_option(asio::socket_base::send_buffer_size(4096));
  server.set_option(asio::socket_base::receive_buffer_size(4096));

  auto pair = std::make_shared<Loopback>(loop);
  HttpConnectionOptions options;
  options.http1.limits.max_chunk_bytes = 1024;
  options.http1.limits.max_metadata_bytes = 2048;
  options.http1.max_queued_bytes = 4096;
  options.http2.max_queued_bytes = 4096;
  Connected client_connection;
  Connected server_connection;
  auto deadline = Clock::now() + std::chrono::seconds(3);
  if (tls) {
    options.alpn =
        version == HttpVersion::kHttp1 ? TlsAlpn::kHttp1 : TlsAlpn::kHttp2;
    TlsOptions server_options;
    server_options.alpn = options.alpn;
    server_options.certificate_file = CONNECTCPP_TEST_CERT;
    server_options.private_key_file = CONNECTCPP_TEST_KEY;
    auto configured =
        ConfigureTlsContext(pair->server_tls, true, server_options);
    if (!configured.ok()) co_return Opened(configured);
    TlsOptions client_options;
    client_options.trust_file = CONNECTCPP_TEST_CERT;
    configured = ConfigureTlsContext(pair->client_tls, false, client_options);
    if (!configured.ok()) co_return Opened(configured);
    using asio::experimental::awaitable_operators::operator&&;
    auto connections =
        co_await (HttpConnection::CreateTls(
                      TlsSocket(std::move(client), pair->client_tls),
                      Role::kClient, "localhost", options, deadline) &&
                  HttpConnection::CreateTls(
                      TlsSocket(std::move(server), pair->server_tls),
                      Role::kServer, "", options, deadline));
    client_connection = std::move(std::get<0>(connections));
    server_connection = std::move(std::get<1>(connections));
  } else {
    client_connection = HttpConnection::Create(std::move(client), Role::kClient,
                                               version, options);
    server_connection = HttpConnection::Create(std::move(server), Role::kServer,
                                               version, options);
  }
  if (!client_connection.ok()) co_return Opened(client_connection.status());
  if (!server_connection.ok()) co_return Opened(server_connection.status());
  pair->client = std::move(*client_connection.value());
  pair->server = std::move(*server_connection.value());
  EXPECT_EQ(pair->client->http_version(), version);
  EXPECT_EQ(pair->server->http_version(), version);
  auto done = [pair](auto exception, Status) {
    EXPECT_FALSE(exception);
    EXPECT_TRUE(pair->joined.try_send(asio::error_code{}));
  };
  asio::co_spawn(loop, pair->client->Run(), done);
  asio::co_spawn(loop, pair->server->Run(), done);

  Metadata request{{":method", "POST"},
                   {":scheme", tls ? "https" : "http"},
                   {":authority", "localhost"},
                   {":path", "/test.Service/Upload"}};
  auto client_stream = co_await pair->client->Open(std::move(request));
  if (!client_stream.ok()) {
    co_await Stop(pair);
    co_return Opened(client_stream.status());
  }
  auto server_stream = co_await pair->server->Accept();
  if (!server_stream.ok()) {
    co_await Stop(pair);
    co_return Opened(server_stream.status());
  }
  co_return Opened(ByteStreamPair{std::move(*client_stream.value()),
                                  std::move(*server_stream.value()),
                                  [pair] { return Stop(pair); }});
}

ByteStreamAdapter LoopbackAdapter(std::string name, HttpVersion version,
                                  bool tls) {
  return {std::move(name), [version, tls](asio::io_context& loop) {
            return OpenLoopback(loop, version, tls);
          }};
}

INSTANTIATE_TEST_SUITE_P(
    TcpAndTls, ByteStreamContract,
    testing::Values(LoopbackAdapter("Http1Tcp", HttpVersion::kHttp1, false),
                    LoopbackAdapter("Http1Tls", HttpVersion::kHttp1, true),
                    LoopbackAdapter("Http2Tcp", HttpVersion::kHttp2, false),
                    LoopbackAdapter("Http2Tls", HttpVersion::kHttp2, true)),
    [](const testing::TestParamInfo<ByteStreamAdapter>& info) {
      return info.param.name;
    });

enum class Fault {
  kDeadline,
  kRead,
  kWrite,
  kCloseSend,
  kWriteStatus,
  kEarlyResponse,
  kCallerCanceled,
};

// Fail only after the other direction starts, so cleanup has work to join.
class FaultingByteStream final : public RecordingByteStream {
 public:
  FaultingByteStream(asio::any_io_executor executor, Fault fault)
      : RecordingByteStream(executor, {{":status", "200"}}),
        fault_(fault),
        reading_(executor, 1),
        writing_(executor, 1),
        stopped_(executor, 2) {}

  asio::awaitable<Status> SetDeadline(Clock::time_point deadline) override {
    if (fault_ == Fault::kDeadline) throw std::runtime_error("deadline");
    co_return co_await RecordingByteStream::SetDeadline(deadline);
  }

  asio::awaitable<Result<Metadata>> ReadHeaders() override {
    if (fault_ == Fault::kRead || fault_ == Fault::kEarlyResponse ||
        fault_ == Fault::kCallerCanceled) {
      co_await writing_.async_receive(asio::use_awaitable);
      if (fault_ == Fault::kRead) throw std::runtime_error("read");
      if (fault_ == Fault::kEarlyResponse)
        co_return co_await RecordingByteStream::ReadHeaders();
    }
    EXPECT_TRUE(reading_.try_send(asio::error_code{}));
    co_await stopped_.async_receive(asio::use_awaitable);
    co_return Result<Metadata>({Code::kCanceled, "stopped", {}});
  }

  asio::awaitable<Status> Write(std::string) override {
    if (fault_ == Fault::kRead || fault_ == Fault::kEarlyResponse ||
        fault_ == Fault::kCallerCanceled) {
      EXPECT_TRUE(writing_.try_send(asio::error_code{}));
      co_await stopped_.async_receive(asio::use_awaitable);
      write_joined = true;
      co_return Status{Code::kCanceled, "stopped", {}};
    }
    if (fault_ == Fault::kWrite || fault_ == Fault::kWriteStatus) {
      co_await reading_.async_receive(asio::use_awaitable);
      write_joined = true;
      if (fault_ == Fault::kWriteStatus)
        co_return Status{Code::kUnavailable, "write failure status", {}};
      throw std::runtime_error("write");
    }
    co_return Status{};
  }

  asio::awaitable<Status> CloseSend(Metadata) override {
    co_await reading_.async_receive(asio::use_awaitable);
    write_joined = true;
    throw std::runtime_error("close send");
  }

  asio::awaitable<Status> Cancel() override {
    ++cancel_calls;
    EXPECT_TRUE(stopped_.try_send(asio::error_code{}));
    if (fault_ == Fault::kCallerCanceled)
      EXPECT_TRUE(stopped_.try_send(asio::error_code{}));
    if (fault_ == Fault::kRead) throw std::runtime_error("cancel");
    if (fault_ == Fault::kWriteStatus)
      co_await asio::post(executor(), asio::use_awaitable);
    co_return Status{};
  }

  asio::awaitable<void> CancelWhenReading(asio::cancellation_signal& signal) {
    co_await reading_.async_receive(asio::use_awaitable);
    signal.emit(asio::cancellation_type::terminal);
  }

  int cancel_calls = 0;
  bool write_joined = false;

 private:
  Fault fault_;
  Notification reading_;
  Notification writing_;
  Notification stopped_;
};

TEST(UnaryByteStream, AdapterFailuresCancelOnceAndJoin) {
  const struct {
    Fault fault;
    Code code;
    const char* message;
  } cases[] = {
      {Fault::kDeadline, Code::kInternal, "deadline setup failed"},
      {Fault::kRead, Code::kInternal, "reader failed"},
      {Fault::kWrite, Code::kInternal, "writer failed"},
      {Fault::kCloseSend, Code::kInternal, "writer failed"},
      {Fault::kWriteStatus, Code::kUnavailable, "write failure status"},
  };
  for (const auto& [fault, code, message] : cases) {
    SCOPED_TRACE(static_cast<int>(fault));
    asio::io_context loop;
    auto stream =
        std::make_shared<FaultingByteStream>(loop.get_executor(), fault);
    asio::steady_timer watchdog(loop, std::chrono::seconds(3));
    watchdog.async_wait([&loop](asio::error_code error) {
      if (error) return;
      ADD_FAILURE() << "unary exchange stalled during adapter failure";
      loop.stop();
    });
    bool finished = false;
    asio::co_spawn(loop, UnaryByteStream(stream, "body"),
                   [&](auto exception, Result<HttpMessage> result) {
                     EXPECT_FALSE(exception);
                     EXPECT_EQ(result.status().code, code);
                     EXPECT_EQ(result.status().message, message);
                     EXPECT_EQ(stream->cancel_calls, 1);
                     EXPECT_EQ(stream->write_joined, fault != Fault::kDeadline);
                     finished = true;
                     watchdog.cancel();
                     loop.stop();
                   });
    loop.run();
    EXPECT_TRUE(finished);
  }
}

TEST(UnaryByteStream, ConcurrentExchangesCancelOnceAndJoin) {
  constexpr std::array cases = {
      std::pair{Fault::kEarlyResponse, Code::kOk},
      std::pair{Fault::kRead, Code::kInternal},
      std::pair{Fault::kWriteStatus, Code::kUnavailable},
      std::pair{Fault::kCallerCanceled, Code::kCanceled},
  };
  constexpr int kRepetitions = 25;
  asio::io_context loop;
  asio::steady_timer watchdog(loop, std::chrono::seconds(4));
  watchdog.async_wait([&loop](asio::error_code error) {
    if (error) return;
    ADD_FAILURE() << "concurrent unary exchanges did not complete and join";
    loop.stop();
  });
  std::atomic<int> remaining{kRepetitions * cases.size()};
  for (int i = 0; i < kRepetitions; ++i) {
    for (const auto& [fault, code] : cases) {
      auto executor = asio::make_strand(loop);
      auto stream = std::make_shared<FaultingByteStream>(executor, fault);
      auto signal = std::make_shared<asio::cancellation_signal>();
      if (fault == Fault::kCallerCanceled) {
        // Keep the adapter and signal alive until the observer returns.
        asio::co_spawn(executor, stream->CancelWhenReading(*signal),
                       [stream, signal](auto error) { EXPECT_FALSE(error); });
      }
      asio::co_spawn(
          executor, UnaryByteStream(stream, "body"),
          asio::bind_cancellation_slot(
              signal->slot(), [&, stream, signal, fault = fault, code = code](
                                  auto error, Result<HttpMessage> result) {
                SCOPED_TRACE(static_cast<int>(fault));
                EXPECT_FALSE(error);
                EXPECT_EQ(result.status().code, code);
                EXPECT_EQ(stream->cancel_calls, 1);
                EXPECT_TRUE(stream->write_joined);
                if (--remaining == 0) loop.stop();
              }));
    }
  }
  constexpr int kWorkers = 4;
  asio::thread_pool workers(kWorkers);
  for (int i = 0; i < kWorkers; ++i)
    asio::post(workers, [&loop] { loop.run(); });
  workers.join();
  EXPECT_EQ(remaining.load(), 0);
}
}  // namespace
}  // namespace connectrpc::test
