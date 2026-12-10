// recording_byte_stream.h | tests/recording_byte_stream.h | rev 0.1.0
#ifndef CONNECTCPP_TESTS_RECORDING_BYTE_STREAM_H_
#define CONNECTCPP_TESTS_RECORDING_BYTE_STREAM_H_

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>

#include "connectrpc/byte_stream.h"

namespace connectrpc::test {
// Server-side adapter with a one-shot initial header block and an empty body.
class RecordingByteStream : public ByteStream {
 public:
  RecordingByteStream(asio::any_io_executor executor, Metadata headers)
      : executor_(std::move(executor)), headers_(std::move(headers)) {}
  asio::any_io_executor executor() const override { return executor_; }
  HttpVersion http_version() const override { return HttpVersion::kHttp2; }
  asio::awaitable<Result<Metadata>> ReadHeaders() override {
    if (++header_reads != 1)
      co_return Result<Metadata>(
          {Code::kFailedPrecondition, "headers already read", {}});
    co_return Result<Metadata>(std::move(headers_));
  }
  asio::awaitable<Result<std::optional<std::string>>> Read() override {
    co_return Result<std::optional<std::string>>(std::nullopt);
  }
  asio::awaitable<Status> SendHeaders(Metadata headers) override {
    response.headers = std::move(headers);
    co_return Status{};
  }
  asio::awaitable<Status> SendResponse(HttpMessage message, Metadata) override {
    response = std::move(message);
    co_return Status{};
  }
  asio::awaitable<Status> Write(std::string bytes) override {
    response.body.append(bytes);
    co_return Status{};
  }
  asio::awaitable<Status> CloseSend(Metadata) override { co_return Status{}; }
  asio::awaitable<Status> FinishSend() override { co_return Status{}; }
  asio::awaitable<Status> DiscardRead() override { co_return Status{}; }
  asio::awaitable<Result<Metadata>> Finish() override {
    co_return Result<Metadata>(Metadata{});
  }
  asio::awaitable<Result<Metadata>> ReadTrailers() override {
    co_return Result<Metadata>(Metadata{});
  }
  asio::awaitable<Status> WaitClosed() override { co_return Status{}; }
  asio::awaitable<Status> SetDeadline(
      std::chrono::steady_clock::time_point value) override {
    deadline = value;
    co_return deadline_status;
  }
  asio::awaitable<Status> Cancel() override {
    canceled = true;
    co_return Status{};
  }

  size_t header_reads = 0;
  HttpMessage response;
  std::optional<std::chrono::steady_clock::time_point> deadline;
  Status deadline_status;
  bool canceled = false;

 private:
  asio::any_io_executor executor_;
  Metadata headers_;
};
}  // namespace connectrpc::test
#endif  // CONNECTCPP_TESTS_RECORDING_BYTE_STREAM_H_
