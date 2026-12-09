#include <asio/co_spawn.hpp>
#include <asio/io_context.hpp>
#include <chrono>
#include <iostream>
#include <string>
#include <utility>

#include "connectrpc/managed_transport.h"

// Optional online probe: tests native system trust without modifying OS stores.
int main(int argc, char** argv) {
  std::string url = argc > 1 ? argv[1] : "https://connectrpc.com";
  if (!url.starts_with("https://")) {
    std::cerr << "Native trust probe requires an HTTPS URL\n";
    return 1;
  }
  asio::io_context loop;
  auto created =
      connectrpc::ManagedTransport::Create(loop.get_executor(), std::move(url));
  if (!created.ok()) {
    std::cerr << created.status().message << '\n';
    return 1;
  }
  auto transport = *created.value();
  bool verified = false;
  auto exchange = [&]() -> asio::awaitable<connectrpc::Status> {
    connectrpc::TransportOptions options;
    options.deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(15);
    connectrpc::Metadata headers{{":method", "GET"}, {":path", "/"}};
    auto opened = co_await transport->Open(std::move(headers), options);
    if (!opened.ok()) co_return opened.status();
    auto stream = std::move(*opened.value());
    auto status = co_await stream->CloseSend({});
    if (status.ok()) status = (co_await stream->ReadHeaders()).status();
    size_t remaining = options.max_body_bytes;
    while (status.ok()) {
      auto next = co_await stream->Read();
      if (!next.ok()) {
        status = next.status();
        break;
      }
      if (!*next.value()) break;
      if ((**next.value()).size() > remaining) {
        status = {connectrpc::Code::kResourceExhausted,
                  "response exceeds probe limit",
                  {}};
        break;
      }
      remaining -= (**next.value()).size();
    }
    if (status.ok()) status = (co_await stream->Finish()).status();
    if (!status.ok()) co_await stream->Cancel();
    co_return status;
  };
  auto probe = [&]() -> asio::awaitable<connectrpc::Status> {
    auto status = co_await exchange();
    auto closed = co_await transport->Close(std::chrono::steady_clock::now() +
                                            std::chrono::seconds(2));
    co_return status.ok() ? closed : status;
  };
  asio::co_spawn(loop, probe(), [&](auto exception, connectrpc::Status status) {
    if (exception)
      std::cerr << "Native trust probe failed\n";
    else if (!status.ok())
      std::cerr << status.message << '\n';
    else
      verified = true;
  });
  loop.run();
  if (verified) std::cout << "System trust and HTTP exchange verified\n";
  return verified ? 0 : 1;
}
