// byte_stream_contract.h | tests/byte_stream_contract.h | rev 0.1.0
#ifndef CONNECTCPP_TESTS_BYTE_STREAM_CONTRACT_H_
#define CONNECTCPP_TESTS_BYTE_STREAM_CONTRACT_H_

#include <asio/awaitable.hpp>
#include <asio/io_context.hpp>
#include <functional>
#include <memory>
#include <string>

#include "connectrpc/byte_stream.h"
#include "gtest/gtest.h"

namespace connectrpc::test {
struct ByteStreamPair {
  std::shared_ptr<ByteStream> client;
  std::shared_ptr<ByteStream> server;
  // Abort the transport as needed and join both endpoints' I/O tasks.
  std::function<asio::awaitable<void>()> close;
};

struct ByteStreamAdapter {
  std::string name;
  // Return a live pair with request headers sent and no body bytes yet.
  // Retain transport state separately from the returned endpoint handles.
  // The unread request must exert backpressure on a one-megabyte upload.
  std::function<asio::awaitable<Result<ByteStreamPair>>(asio::io_context&)>
      open;
};

class ByteStreamContract : public testing::TestWithParam<ByteStreamAdapter> {
 protected:
  void Exercise(
      std::function<asio::awaitable<void>(ByteStreamPair&)> operation);
};
}  // namespace connectrpc::test
#endif  // CONNECTCPP_TESTS_BYTE_STREAM_CONTRACT_H_
