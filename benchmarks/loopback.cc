// loopback.cc | benchmarks/loopback.cc | rev 0.1.0
#include <algorithm>
#include <asio/co_spawn.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/steady_timer.hpp>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <ctime>
#include <exception>
#include <iostream>
#include <locale>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "connectrpc/http_connection.h"
#include "connectrpc/rpc.h"
#include "google/protobuf/wrappers.pb.h"

namespace {
using Clock = std::chrono::steady_clock;
using Message = google::protobuf::BytesValue;
using Tcp = asio::ip::tcp;
using connectrpc::ByteStream;
using connectrpc::Client;
using connectrpc::Code;
using connectrpc::HttpConnection;
using connectrpc::HttpVersion;
using connectrpc::Metadata;
using connectrpc::Status;
constexpr char kUnary[] = "/benchmark.Loopback/Unary";
constexpr char kServerStream[] = "/benchmark.Loopback/ServerStream";
constexpr int kStreamMessages = 3;

struct Parameters {
  HttpVersion version;
  bool stream;
  int bytes = 0;
  int calls = 0;
  int warmup = 0;
};

struct Measurements {
  std::vector<double> latency_us;
  double seconds = 0;
  double cpu_seconds = -1;
};

bool ParseInt(std::string_view text, int minimum, int maximum, int& value) {
  auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
  return parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() &&
         value >= minimum && value <= maximum;
}

double ProcessCpuSeconds() {
#ifdef _WIN32
  // The Windows CRT clock reports elapsed time.
  return -1;
#else
  const auto ticks = std::clock();
  return ticks == std::clock_t(-1)
             ? -1
             : static_cast<double>(ticks) / CLOCKS_PER_SEC;
#endif
}

Status Register(connectrpc::Server& server) {
  auto registered = server.RegisterUnary<Message, Message>(
      kUnary,
      [](connectrpc::Request<Message> request)
          -> asio::awaitable<connectrpc::Response<Message>> {
        co_return connectrpc::Response<Message>{
            {}, std::move(request.message), {}, {{"profile-result", "echo"}}};
      });
  if (!registered.ok()) return registered;
  return server.RegisterServerStream<Message, Message>(
      kServerStream,
      [](connectrpc::Request<Message> request,
         connectrpc::TypedStream<Message, Message> output)
          -> asio::awaitable<connectrpc::StreamCompletion> {
        for (int i = 0; i < kStreamMessages; ++i) {
          auto status = co_await output.Write(request.message);
          if (!status.ok())
            co_return connectrpc::StreamCompletion{std::move(status), {}};
        }
        co_return connectrpc::StreamCompletion{{},
                                               {{"profile-result", "echo"}}};
      });
}

asio::awaitable<Status> Unary(const Client& client, const Message& request,
                              Clock::time_point deadline) {
  connectrpc::CallOptions options;
  options.transport.deadline = deadline;
  auto response =
      co_await client.Unary<Message, Message>(kUnary, request, options);
  if (!response.status.ok()) co_return std::move(response.status);
  if (!response.message || response.message->value() != request.value() ||
      response.trailers != Metadata{{"profile-result", "echo"}})
    co_return Status{Code::kDataLoss, "unary echo mismatch", {}};
  co_return Status{};
}

asio::awaitable<Status> ServerStream(const Client& client,
                                     const Message& request,
                                     Clock::time_point deadline) {
  connectrpc::StreamCallOptions options;
  options.deadline = deadline;
  options.accept_gzip = false;
  auto opened = co_await client.ServerStream<Message, Message>(
      kServerStream, request, options);
  if (!opened.ok()) co_return opened.status();
  auto& stream = *opened.value();
  for (int i = 0; i < kStreamMessages; ++i) {
    auto item = co_await stream.Read();
    if (!item.ok()) co_return item.status();
    if (!*item.value() || (**item.value()).value() != request.value())
      co_return Status{Code::kDataLoss, "streamed echo mismatch", {}};
  }
  auto end = co_await stream.Read();
  if (!end.ok()) co_return end.status();
  auto completion = co_await stream.Finish();
  if (!completion.status.ok()) co_return std::move(completion.status);
  if (*end.value() ||
      completion.trailers != Metadata{{"profile-result", "echo"}})
    co_return Status{Code::kDataLoss, "streamed completion mismatch", {}};
  co_return Status{};
}

asio::awaitable<Status> RunBatch(const Client& client, const Message& request,
                                 bool stream, int count,
                                 Measurements* measured) {
  if (measured) measured->latency_us.reserve(count);
  const auto begin = Clock::now();
  const auto cpu_begin = ProcessCpuSeconds();
  for (int i = 0; i < count; ++i) {
    const auto start = Clock::now();
    const auto deadline = start + std::chrono::seconds(10);
    auto status = stream ? co_await ServerStream(client, request, deadline)
                         : co_await Unary(client, request, deadline);
    if (!status.ok()) co_return status;
    if (measured)
      measured->latency_us.push_back(
          std::chrono::duration<double, std::micro>(Clock::now() - start)
              .count());
  }
  if (measured) {
    const auto cpu_end = ProcessCpuSeconds();
    measured->seconds =
        std::chrono::duration<double>(Clock::now() - begin).count();
    if (cpu_begin >= 0 && cpu_end >= cpu_begin)
      measured->cpu_seconds = cpu_end - cpu_begin;
  }
  co_return Status{};
}

Status Run(const Parameters& parameters, Measurements& measured) {
  asio::io_context loop;
  Tcp::acceptor acceptor(loop, {asio::ip::address_v4::loopback(), 0});
  Tcp::socket client_socket(loop);
  client_socket.connect(acceptor.local_endpoint());
  Tcp::socket server_socket = acceptor.accept();
  client_socket.set_option(Tcp::no_delay(true));
  server_socket.set_option(Tcp::no_delay(true));
  auto client_connection =
      HttpConnection::Create(std::move(client_socket),
                             HttpConnection::Role::kClient, parameters.version);
  if (!client_connection.ok()) return client_connection.status();
  auto server_connection =
      HttpConnection::Create(std::move(server_socket),
                             HttpConnection::Role::kServer, parameters.version);
  if (!server_connection.ok()) return server_connection.status();
  auto client_transport = std::move(*client_connection.value());
  auto server_transport = std::move(*server_connection.value());
  connectrpc::Server server;
  auto registration = Register(server);
  if (!registration.ok()) return registration;
  Client client({}, [client_transport](Metadata headers,
                                       connectrpc::TransportOptions options) {
    headers.emplace(headers.begin(), ":scheme", "http");
    headers.emplace(headers.begin(), ":authority", "localhost");
    // Connect unary advertises gzip by default. Both workloads use identity.
    for (auto& [name, value] : headers)
      if (name == "accept-encoding") value = "identity";
    return client_transport->Open(std::move(headers), options.deadline);
  });
  Message request;
  auto& payload = *request.mutable_value();
  payload.resize(parameters.bytes);
  for (size_t i = 0; i < payload.size(); ++i)
    payload[i] = static_cast<char>(i % 251);

  Status outcome;
  bool stopping = false;
  int remaining = 3;
  asio::steady_timer watchdog(loop);
  watchdog.expires_after(std::chrono::minutes(10));
  watchdog.async_wait([&](asio::error_code error) {
    if (!error) {
      outcome = {Code::kDeadlineExceeded, "loopback run stalled", {}};
      loop.stop();
    }
  });
  auto joined = [&] {
    if (--remaining == 0) watchdog.cancel();
  };
  auto transport_done = [&](std::exception_ptr exception, Status status) {
    if (outcome.ok() && (exception || !stopping))
      outcome = exception || status.ok()
                    ? Status{Code::kInternal, "loopback transport stopped", {}}
                    : std::move(status);
    joined();
  };
  asio::co_spawn(loop, client_transport->Run(), transport_done);
  asio::co_spawn(loop,
                 connectrpc::ServeHttpConnection(
                     server_transport,
                     [&server](std::shared_ptr<ByteStream> stream) {
                       return server.HandleHttpStream(std::move(stream));
                     }),
                 transport_done);
  auto workload = [&]() -> asio::awaitable<Status> {
    auto warmup = co_await RunBatch(client, request, parameters.stream,
                                    parameters.warmup, nullptr);
    if (!warmup.ok()) co_return warmup;
    co_return co_await RunBatch(client, request, parameters.stream,
                                parameters.calls, &measured);
  };
  auto stop = [&]() -> asio::awaitable<Status> {
    auto client_closed = co_await client_transport->Cancel();
    auto server_closed = co_await server_transport->Cancel();
    co_return client_closed.ok() ? server_closed : client_closed;
  };
  asio::co_spawn(
      loop, workload(), [&](std::exception_ptr exception, Status status) {
        if (outcome.ok())
          outcome =
              exception
                  ? Status{Code::kInternal, "loopback RPC task failed", {}}
                  : std::move(status);
        stopping = true;
        asio::co_spawn(
            loop, stop(), [&](std::exception_ptr error, Status stopped) {
              if (outcome.ok())
                outcome = error ? Status{Code::kInternal,
                                         "loopback shutdown task failed",
                                         {}}
                                : std::move(stopped);
              joined();
            });
      });
  loop.run();
  return outcome;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 6) {
    std::cerr << "Usage: connectcpp_loopback_benchmark http1|http2 "
                 "unary|server-stream BYTES CALLS WARMUP\n";
    return 2;
  }
  const std::string_view version(argv[1]);
  const std::string_view shape(argv[2]);
  Parameters parameters{
      version == "http1" ? HttpVersion::kHttp1 : HttpVersion::kHttp2,
      shape == "server-stream"};
  if ((version != "http1" && version != "http2") ||
      (shape != "unary" && !parameters.stream) ||
      !ParseInt(argv[3], 0, 1024 * 1024, parameters.bytes) ||
      !ParseInt(argv[4], 1, 1000000, parameters.calls) ||
      !ParseInt(argv[5], 0, 10000, parameters.warmup)) {
    std::cerr << "Invalid loopback settings\n";
    return 2;
  }
  Measurements measured;
  try {
    auto status = Run(parameters, measured);
    if (!status.ok() ||
        measured.latency_us.size() != static_cast<size_t>(parameters.calls) ||
        measured.seconds <= 0) {
      std::cerr << "Loopback failed: " << status.message << '\n';
      return 1;
    }
  } catch (const std::exception& error) {
    std::cerr << "Loopback failed: " << error.what() << '\n';
    return 1;
  }
  std::sort(measured.latency_us.begin(), measured.latency_us.end());
  auto percentile = [&](size_t percentage) {
    return measured
        .latency_us[(measured.latency_us.size() * percentage + 99) / 100 - 1];
  };
  std::cout.imbue(std::locale::classic());
  std::cout.precision(10);
  std::cout
      << "http,shape,payload_bytes,calls,warmup,response_messages_per_call,"
         "wall_seconds,process_cpu_seconds,calls_per_second,p50_us,p95_us,p99_"
         "us\n"
      << version << ',' << shape << ',' << parameters.bytes << ','
      << parameters.calls << ',' << parameters.warmup << ','
      << (parameters.stream ? kStreamMessages : 1) << ',' << measured.seconds
      << ',' << measured.cpu_seconds << ','
      << parameters.calls / measured.seconds << ',' << percentile(50) << ','
      << percentile(95) << ',' << percentile(99) << '\n';
  return std::cout ? 0 : 1;
}
