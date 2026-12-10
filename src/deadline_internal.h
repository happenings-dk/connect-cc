// deadline_internal.h | src/deadline_internal.h | rev 0.1.0
#ifndef CONNECTCPP_SRC_DEADLINE_INTERNAL_H_
#define CONNECTCPP_SRC_DEADLINE_INTERNAL_H_

#include <chrono>

namespace connectrpc::internal_deadline {
// Callers validate the timeout as positive before converting it.
inline std::chrono::steady_clock::time_point After(
    std::chrono::milliseconds timeout) {
  using Clock = std::chrono::steady_clock;
  const auto maximum = (Clock::time_point::max)();
  if (timeout > std::chrono::duration_cast<std::chrono::milliseconds>(
                    (Clock::duration::max)()))
    return maximum;
  const auto delay = std::chrono::duration_cast<Clock::duration>(timeout);
  const auto now = Clock::now();
  return now > maximum - delay ? maximum : now + delay;
}
}  // namespace connectrpc::internal_deadline
#endif  // CONNECTCPP_SRC_DEADLINE_INTERNAL_H_
