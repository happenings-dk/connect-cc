#ifndef CONNECTCPP_INCLUDE_CONNECTRPC_INTERCEPTOR_H_
#define CONNECTCPP_INCLUDE_CONNECTRPC_INTERCEPTOR_H_

#include <asio/awaitable.hpp>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>

#include "connectrpc/status.h"
#include "connectrpc/streaming_protocol.h"

namespace connectrpc {
struct CallInfo {
  std::string procedure;
  StreamShape shape = StreamShape::kUnary;
  Protocol protocol = Protocol::kConnect;
  Codec codec = Codec::kProtobuf;
  bool client = true;
  bool use_get = false;
  std::chrono::steady_clock::time_point deadline =
      (std::chrono::steady_clock::time_point::max)();
};
// One instance per call. Request hooks may await cooperative asynchronous work;
// other hooks are synchronous and must not block or throw. Metadata contains
// application fields, not protocol-owned HTTP fields. Hooks for a single call
// do not overlap, but may execute on different threads. OnComplete is called
// once for entered interceptors, including canceled/abandoned calls. A dropped
// call can complete from the thread releasing its final state.
class CallInterceptor {
 public:
  CallInterceptor() = default;
  CallInterceptor(const CallInterceptor&) = delete;
  CallInterceptor& operator=(const CallInterceptor&) = delete;
  virtual ~CallInterceptor() = default;
  virtual asio::awaitable<Status> OnRequest(Metadata& headers);
  virtual void OnResponseHeaders(Metadata& headers);
  virtual void OnResponseTrailers(Metadata& trailers);
  // Counts serialized, uncompressed message bytes; does not expose payloads.
  virtual void OnMessage(bool outbound, size_t bytes);
  // An exception here is contained so remaining completion hooks still run.
  virtual void OnComplete(const Status& status);
};
// Factories may run concurrently for distinct calls. Return nullptr to opt out
// of a particular procedure. The CallInfo reference remains valid throughout
// the resulting interceptor's lifetime. Factories must not block or throw.
using Interceptor =
    std::function<std::unique_ptr<CallInterceptor>(const CallInfo&)>;
}  // namespace connectrpc
#endif  // CONNECTCPP_INCLUDE_CONNECTRPC_INTERCEPTOR_H_
