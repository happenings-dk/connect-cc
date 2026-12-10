// interceptor_internal.h | src/interceptor_internal.h | rev 0.1.0
#ifndef CONNECTCPP_SRC_INTERCEPTOR_INTERNAL_H_
#define CONNECTCPP_SRC_INTERCEPTOR_INTERNAL_H_

#include <vector>

#include "connectrpc/interceptor.h"

namespace connectrpc::internal_interceptor {
class Call {
 public:
  static Result<std::shared_ptr<Call>> Create(
      const std::vector<Interceptor>& interceptors, CallInfo info);
  ~Call();
  Call(const Call&) = delete;
  Call& operator=(const Call&) = delete;
  asio::awaitable<Result<Metadata>> Start(Metadata headers);
  void ResponseHeaders(Metadata& headers);
  void ResponseTrailers(Metadata& trailers);
  void Message(bool outbound, size_t bytes);
  void Complete(const Status& status) noexcept;

 private:
  explicit Call(CallInfo info);
  static asio::awaitable<Result<Metadata>> StartOwned(
      std::shared_ptr<Call> call, Metadata headers);
  static asio::awaitable<Result<Metadata>> RunRequest(
      std::shared_ptr<Call> call, Metadata headers);
  // Declared before hooks so factory-borrowed references outlive hooks.
  CallInfo info_;
  std::vector<std::unique_ptr<CallInterceptor>> hooks_;
  size_t active_ = 0;
  bool started_ = false;
  bool headers_ = false;
  bool trailers_ = false;
  bool completed_ = false;
  // Start retains the same shared state without requiring inheritance.
  std::weak_ptr<Call> self_;
};
}  // namespace connectrpc::internal_interceptor
#endif  // CONNECTCPP_SRC_INTERCEPTOR_INTERNAL_H_
